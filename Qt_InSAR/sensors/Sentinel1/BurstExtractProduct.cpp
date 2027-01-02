#include "sensors/Sentinel1/BurstExtractProduct.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>

#include <complex>

namespace {

// {role}_{date}_{SW}_{POL}_B{NN}.tif → (SW, POL); 日期段可缺省
// 倒数第 3 段 = 子条带, 倒数第 2 段 = 极化, 末段 = B{NN}
void parseNameForBand(const QString& baseName, QString* swath, QString* pol)
{
    const QStringList seg = baseName.split('_');
    if (seg.size() >= 3 && seg.last().startsWith('B')) {
        *pol = seg.at(seg.size() - 2);
        *swath = seg.at(seg.size() - 3);
    }
}

QDateTime parseIso(const QString& s)
{
    const QDateTime t = QDateTime::fromString(s, Qt::ISODateWithMs);
    return t.isValid() ? t : QDateTime::fromString(s, Qt::ISODate);
}

} // namespace

bool BurstExtractProduct::open(const QString& path)
{
    close();
    const QFileInfo fi(path);
    if (!fi.exists()) {
        qWarning() << "[BurstProduct] file not found:" << path;
        return false;
    }
    const QString jsonPath = fi.path() + "/" + fi.completeBaseName() + ".json";
    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) {
        qWarning() << "[BurstProduct] sidecar not found:" << jsonPath;
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    f.close();
    if (!doc.isObject()) {
        qWarning() << "[BurstProduct] sidecar invalid JSON:" << jsonPath;
        return false;
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("productType")).toString()
        != QStringLiteral("BurstExtract")) {
        qWarning() << "[BurstProduct] not a BurstExtract sidecar:" << jsonPath;
        return false;
    }

    if (!mReader.open(path)) {
        qWarning() << "[BurstProduct] cannot open TIFF:" << path;
        return false;
    }
    const int w = mReader.width();
    const int h = mReader.height();
    if (w <= 0 || h <= 0) {
        close();
        return false;
    }

    mPath = path;
    mBaseName = fi.completeBaseName();
    const QJsonObject burst = root.value(QStringLiteral("burst")).toObject();
    QString swath, pol;
    parseNameForBand(mBaseName, &swath, &pol);

    // ── 单波段描述符: 配准管线所需字段全部来自 sidecar ──
    mBand = SarBandDescriptor();
    mBand.index = 0;
    mBand.polarization = pol;
    mBand.subSwath = swath;
    mBand.rasterPath = path;
    mBand.rasterSize = QSize(w, h);
    mBand.dataType = QStringLiteral("CFloat32");
    mBand.isComplex = true;
    mBand.burstCount = 1;
    mBand.linesPerBurst = burst.value(QStringLiteral("lines")).toInt(h);
    mBand.samplesPerBurst = w;
    mBand.burstStartLines = {0};
    const QDateTime tAz = parseIso(burst.value(QStringLiteral("azimuthTime")).toString());
    const QDateTime tSn = parseIso(burst.value(QStringLiteral("sensingTime")).toString());
    mBand.burstAzimuthTimes = {tAz};
    mBand.burstSensingTimes = {tSn};
    mBand.burstAzimuthAnxTimes = {burst.value(QStringLiteral("azimuthAnxTime")).toDouble()};
    const qint64 absId = static_cast<qint64>(
        burst.value(QStringLiteral("absoluteId")).toDouble());
    mBand.burstAbsoluteIds = {absId};
    mBand.burstByteOffsets = {0};
    mBand.azimuthFmRate = burst.value(QStringLiteral("azimuthFmRate")).toDouble();
    mBand.azimuthSteeringRate =
        burst.value(QStringLiteral("azimuthSteeringRate")).toDouble();
    mBand.azimuthFrequency = burst.value(QStringLiteral("azimuthFrequency")).toDouble();
    mBand.burstTimeStart = tAz;
    mBand.burstTimeStop = tAz;

    // ── 传感器信息 (sidecar sensor 段) ──
    mSensorInfo = SarSensorInfo();
    const QJsonObject sensor = root.value(QStringLiteral("sensor")).toObject();
    mSensorInfo.sensorType = sensor.value(QStringLiteral("sensorType"))
        .toString(QStringLiteral("Sentinel-1"));
    mSensorInfo.missionId = sensor.value(QStringLiteral("missionId")).toString();
    mSensorInfo.acquisitionMode = sensor.value(QStringLiteral("acquisitionMode"))
        .toString(QStringLiteral("IW"));
    mSensorInfo.acquisitionStart =
        parseIso(sensor.value(QStringLiteral("acquisitionStart")).toString());
    mSensorInfo.acquisitionStop = mSensorInfo.acquisitionStart;
    mSensorInfo.orbitDirection = sensor.value(QStringLiteral("orbitDirection")).toString();
    mSensorInfo.relativeOrbit = sensor.value(QStringLiteral("relativeOrbit")).toInt();
    mSensorInfo.productType = SarProductType::SLC;
    mSensorInfo.wavelength = sensor.value(QStringLiteral("wavelength")).toDouble();
    mSensorInfo.nearRange = sensor.value(QStringLiteral("nearRange")).toDouble();
    mSensorInfo.farRange = sensor.value(QStringLiteral("farRange")).toDouble();
    mSensorInfo.rangeSpacing = sensor.value(QStringLiteral("rangeSpacing")).toDouble();
    mSensorInfo.azimuthSpacing = sensor.value(QStringLiteral("azimuthSpacing")).toDouble();
    mSensorInfo.prf = sensor.value(QStringLiteral("prf")).toDouble();
    mSensorInfo.incidenceAngleMid =
        sensor.value(QStringLiteral("incidenceAngleMid")).toDouble();
    mSensorInfo.rangeSamples = w;
    mSensorInfo.azimuthSamples = h;
    if (mSensorInfo.prf <= 0 && mBand.azimuthFrequency > 0)
        mSensorInfo.prf = mBand.azimuthFrequency;
    if (!pol.isEmpty() && !mSensorInfo.polarizations.contains(pol))
        mSensorInfo.polarizations.append(pol);

    // 波段距离几何 (sidecar sensor 段; 配准 OrbitInitializer/TopoPhaseRemover 用)
    mBand.nearRange = mSensorInfo.nearRange;
    mBand.rangeSpacing = mSensorInfo.rangeSpacing;
    mBand.azimuthSpacing = mSensorInfo.azimuthSpacing;

    // ── DC 多项式 (sidecar burst 段) → 最小 annotation ──
    const QJsonArray dcArr = burst.value(QStringLiteral("dataDcPoly")).toArray();
    QVector<double> dcPoly;
    for (const auto& v : dcArr) dcPoly.append(v.toDouble());
    const double dcT0 = burst.value(QStringLiteral("dcT0")).toDouble();
    if (!dcPoly.isEmpty()) {
        DopplerEstimate de;
        de.azimuthTime = tAz;
        de.t0 = dcT0;
        de.dataDcPoly = dcPoly;
        mAnnotation.dopplerEstimates.append(de);
    }

    // ── 轨道矢量 (sidecar orbit 段) ──
    const QJsonObject orbit = root.value(QStringLiteral("orbit")).toObject();
    const QJsonArray vecs = orbit.value(QStringLiteral("vectors")).toArray();
    for (const auto& v : vecs) {
        const QJsonObject o = v.toObject();
        OrbitStateVector osv;
        osv.utcTime = parseIso(o.value(QStringLiteral("utcTime")).toString());
        osv.relativeTime = o.value(QStringLiteral("relativeTime")).toDouble();
        osv.x = o.value(QStringLiteral("x")).toDouble();
        osv.y = o.value(QStringLiteral("y")).toDouble();
        osv.z = o.value(QStringLiteral("z")).toDouble();
        osv.vx = o.value(QStringLiteral("vx")).toDouble();
        osv.vy = o.value(QStringLiteral("vy")).toDouble();
        osv.vz = o.value(QStringLiteral("vz")).toDouble();
        mOrbitVectors.append(osv);
    }

    qDebug() << "[BurstProduct] opened" << mBaseName
             << swath << pol << w << "x" << h
             << "orbitVectors=" << mOrbitVectors.size()
             << "fmRate=" << mBand.azimuthFmRate
             << "prf=" << mBand.azimuthFrequency;
    return true;
}

void BurstExtractProduct::close()
{
    mReader.close();
    mPath.clear();
    mBaseName.clear();
    mBand = SarBandDescriptor();
    mSensorInfo = SarSensorInfo();
    mOrbitVectors.clear();
    mAnnotation = SlcAnnotation();
}

QMap<QString, SlcAnnotation> BurstExtractProduct::allAnnotations() const
{
    QMap<QString, SlcAnnotation> m;
    if (mBand.subSwath.isEmpty() || mBand.polarization.isEmpty()) return m;
    m.insert(mBand.subSwath + "/" + mBand.polarization, mAnnotation);
    return m;
}

QString BurstExtractProduct::sensorType() const
{
    return mSensorInfo.sensorType.isEmpty()
        ? QStringLiteral("Sentinel-1") : mSensorInfo.sensorType;
}

QString BurstExtractProduct::acquisitionMode() const
{
    return mSensorInfo.acquisitionMode.isEmpty()
        ? QStringLiteral("IW") : mSensorInfo.acquisitionMode;
}

QList<SarBandDescriptor> BurstExtractProduct::bandsByPolarization(const QString& pol) const
{
    if (mBand.polarization == pol) return {mBand};
    return {};
}

QVector<std::complex<float>> BurstExtractProduct::readComplexSamples(
    int bandIndex, int x0, int y0, int w, int h)
{
    if (bandIndex != 0 || !mReader.isOpen()) return {};
    return mReader.readBandWindow(0, x0, y0, w, h);
}
