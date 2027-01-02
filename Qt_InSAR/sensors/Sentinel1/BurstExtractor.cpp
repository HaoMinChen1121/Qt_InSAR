#include "sensors/Sentinel1/BurstExtractor.h"
#include "sensors/Sentinel1/BurstView.h"
#include "domain/SarComplexTypes.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>

#include <complex>

namespace {

bool writeSidecarJson(const BurstView& view, const QString& jsonPath,
                      const BurstExtractor::Options& opt)
{
    const BurstInfo& bi = view.info();
    QJsonObject root;
    root.insert(QStringLiteral("productType"), QStringLiteral("BurstExtract"));
    root.insert(QStringLiteral("created"),
                QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    root.insert(QStringLiteral("source"), opt.source);
    root.insert(QStringLiteral("sourceRaster"), view.rasterPath());
    root.insert(QStringLiteral("sourceSampleFormat"), view.sourceDataType());

    QJsonObject burst;
    burst.insert(QStringLiteral("index"), bi.index);
    burst.insert(QStringLiteral("burstNumber"), bi.index + 1);
    burst.insert(QStringLiteral("firstLine"), bi.firstLine);
    burst.insert(QStringLiteral("lines"), bi.lines);
    burst.insert(QStringLiteral("samples"), bi.samples);
    burst.insert(QStringLiteral("byteOffset"), static_cast<double>(bi.byteOffset));
    burst.insert(QStringLiteral("azimuthTime"),
                 bi.azimuthTime.isValid()
                     ? bi.azimuthTime.toString(Qt::ISODateWithMs) : QString());
    burst.insert(QStringLiteral("sensingTime"),
                 bi.sensingTime.isValid()
                     ? bi.sensingTime.toString(Qt::ISODateWithMs) : QString());
    burst.insert(QStringLiteral("azimuthAnxTime"), bi.azimuthAnxTime);
    burst.insert(QStringLiteral("azimuthFmRate"), bi.azimuthFmRate);
    burst.insert(QStringLiteral("azimuthFrequency"), bi.azimuthFrequency);
    burst.insert(QStringLiteral("absoluteId"), static_cast<double>(bi.absoluteId));
    burst.insert(QStringLiteral("azimuthSteeringRate"), opt.azimuthSteeringRate);
    QJsonArray dcArr;
    for (double v : bi.dataDcPoly) dcArr.append(v);
    burst.insert(QStringLiteral("dataDcPoly"), dcArr);
    burst.insert(QStringLiteral("dcT0"), bi.dcT0);
    root.insert(QStringLiteral("burst"), burst);

    QJsonObject fmt;
    fmt.insert(QStringLiteral("outputSampleFormat"), QStringLiteral("CFloat32"));
    fmt.insert(QStringLiteral("complexConversion"),
               view.sourceDataType() == QStringLiteral("CInt16")
                   ? QStringLiteral("int16_IQ_to_float32_complex")
                   : QStringLiteral("float32_complex_passthrough"));
    root.insert(QStringLiteral("format"), fmt);

    // ── 配准上下文: BurstExtractProduct 据此还原可配准的单 burst 产品 ──
    if (opt.sensorInfo) {
        const SarSensorInfo& si = *opt.sensorInfo;
        QJsonObject sensor;
        sensor.insert(QStringLiteral("sensorType"),
            si.sensorType.isEmpty() ? QStringLiteral("Sentinel-1") : si.sensorType);
        sensor.insert(QStringLiteral("missionId"), si.missionId);
        sensor.insert(QStringLiteral("acquisitionMode"),
            si.acquisitionMode.isEmpty() ? QStringLiteral("IW") : si.acquisitionMode);
        sensor.insert(QStringLiteral("acquisitionStart"),
            si.acquisitionStart.isValid()
                ? si.acquisitionStart.toString(Qt::ISODateWithMs) : QString());
        sensor.insert(QStringLiteral("wavelength"), si.wavelength);
        sensor.insert(QStringLiteral("nearRange"), si.nearRange);
        sensor.insert(QStringLiteral("farRange"), si.farRange);
        sensor.insert(QStringLiteral("rangeSpacing"), si.rangeSpacing);
        sensor.insert(QStringLiteral("azimuthSpacing"), si.azimuthSpacing);
        sensor.insert(QStringLiteral("prf"), si.prf);
        sensor.insert(QStringLiteral("incidenceAngleMid"), si.incidenceAngleMid);
        sensor.insert(QStringLiteral("relativeOrbit"), si.relativeOrbit);
        sensor.insert(QStringLiteral("orbitDirection"),
            opt.orbitDirection.isEmpty() ? si.orbitDirection : opt.orbitDirection);
        root.insert(QStringLiteral("sensor"), sensor);
    }

    if (opt.orbitVectors && !opt.orbitVectors->isEmpty()) {
        QJsonObject orbit;
        orbit.insert(QStringLiteral("direction"), opt.orbitDirection);
        QJsonArray vecs;
        for (const OrbitStateVector& o : *opt.orbitVectors) {
            QJsonObject v;
            v.insert(QStringLiteral("utcTime"),
                o.utcTime.isValid() ? o.utcTime.toString(Qt::ISODateWithMs) : QString());
            v.insert(QStringLiteral("relativeTime"), o.relativeTime);
            v.insert(QStringLiteral("x"), o.x);
            v.insert(QStringLiteral("y"), o.y);
            v.insert(QStringLiteral("z"), o.z);
            v.insert(QStringLiteral("vx"), o.vx);
            v.insert(QStringLiteral("vy"), o.vy);
            v.insert(QStringLiteral("vz"), o.vz);
            vecs.append(v);
        }
        orbit.insert(QStringLiteral("vectors"), vecs);
        root.insert(QStringLiteral("orbit"), orbit);
    }

    root.insert(QStringLiteral("note"),
        QStringLiteral("Non-destructive extraction — original product untouched. "
                       "Output is a test artifact, not a Sentinel-1 original-format replica."));

    QSaveFile f(jsonPath);
    if (!f.open(QIODevice::WriteOnly)) {
        qWarning() << "[BurstExtractor] cannot write sidecar:" << jsonPath;
        return false;
    }
    auto data=QJsonDocument(root).toJson();return f.write(data)==data.size() && f.commit();
}

} // namespace

QString BurstExtractor::makeBaseName(const QString& role, const QString& swath,
                                     const QString& pol, int burstIndex,
                                     const QString& date)
{
    return date.isEmpty()
        ? QStringLiteral("%1_%2_%3_B%4")
              .arg(role, swath, pol)
              .arg(burstIndex + 1, 2, 10, QChar('0'))
        : QStringLiteral("%1_%2_%3_%4_B%5")
              .arg(role, date, swath, pol)
              .arg(burstIndex + 1, 2, 10, QChar('0'));
}

bool BurstExtractor::extract(BurstView& view, const QString& outDir,
                             const QString& baseName, const Options& opt)
{
    if (!view.isOpen()) {
        qWarning() << "[BurstExtractor] view not open";
        return false;
    }
    QDir().mkpath(outDir);
    const QString tifPath = outDir + "/" + baseName + ".tif";
    if (QFileInfo::exists(tifPath)) {
        if (!opt.overwrite) {
            qWarning() << "[BurstExtractor] output exists, skipped:" << tifPath;
            return false;
        }
        QFile::remove(tifPath);
    }

    const int w = view.width();
    const int h = view.height();
    GDALDriverH drv = GDALGetDriverByName("GTiff");
    GDALDatasetH hOut = GDALCreate(drv, tifPath.toUtf8().constData(),
                                   w, h, 1, GDT_CFloat32, nullptr);
    if (!hOut) {
        qWarning() << "[BurstExtractor] cannot create output:" << tifPath;
        return false;
    }
    double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    GDALSetGeoTransform(hOut, gt);

    QVector<std::complex<float>> buf(static_cast<size_t>(w) * 256);
    const int tileRows = 256;
    for (int r0 = 0; r0 < h; r0 += tileRows) {
        if(opt.cancelled&&opt.cancelled()){GDALClose(hOut);QFile::remove(tifPath);return false;}
        const int n = std::min(tileRows, h - r0);
        if (!view.readWindow(0, r0, w, n, buf.data())) {
            qWarning() << "[BurstExtractor] readWindow failed at row" << r0;
            GDALClose(hOut);
            QFile::remove(tifPath);
            return false;
        }
        // CFloat32 与 std::complex<float> 内存布局一致 (管线既有约定)
        if (GDALRasterIO(GDALGetRasterBand(hOut, 1), GF_Write, 0, r0, w, n,
                         reinterpret_cast<CFloat32*>(buf.data()), w, n,
                         GDT_CFloat32, 0, 0) != CE_None) {
            qWarning() << "[BurstExtractor] write failed at row" << r0;
            GDALClose(hOut);
            QFile::remove(tifPath);
            return false;
        }
    }
    GDALClose(hOut);

    if(opt.writeSidecar&&!writeSidecarJson(view,outDir+"/"+baseName+".json",opt)){QFile::remove(tifPath);return false;}

    qDebug() << "[BurstExtractor] SUCCESS" << tifPath << w << "x" << h;
    return true;
}

int BurstExtractor::extractAll(const QString& rasterPath,
                               const QVector<BurstInfo>& bursts,
                               const QString& outDir,
                               const QString& rolePrefix,
                               const QString& swath, const QString& pol,
                               const QString& date,
                               const Options& opt)
{
    int ok = 0;
    for (const BurstInfo& bi : bursts) {
        BurstView view;
        if (!view.open(rasterPath, bi)) {
            qWarning() << "[BurstExtractor] open failed for burst"
                       << (bi.index + 1) << ":" << rasterPath;
            continue;
        }
        if (extract(view, outDir,
                    makeBaseName(rolePrefix, swath, pol, bi.index, date), opt))
            ++ok;
        view.close();
    }
    return ok;
}
