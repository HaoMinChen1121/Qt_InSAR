#include "sensors/Sentinel1/Sentinel1Product.h"
#include "io/SAFE/SafePeriod.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QDomDocument>
#include <QDebug>
#include <algorithm>
#include <cmath>

#include <gdal_priv.h>
#include <cpl_conv.h>
#include <cpl_port.h>
#include <cpl_vsi.h>
#include <cpl_string.h>
#include "io/SAFE/SlcAnnotationReader.h"
#include "domain/SarComplexTypes.h"

static constexpr int S1_ORBIT_REPEAT_CYCLE = 175; // Sentinel-1 12天/175轨道重复周期

// ESA 相对轨道号约定: rel = ((abs − 73) % 175) + 1
// (S1A/S1B 重复周期起点均为绝对轨道 73; 实测 abs 40626 → rel 129, 与 ASF Path 一致)
int Sentinel1Product::s1RelativeOrbit(int absOrbit)
{
    return ((absOrbit - 73) % S1_ORBIT_REPEAT_CYCLE + S1_ORBIT_REPEAT_CYCLE)
        % S1_ORBIT_REPEAT_CYCLE + 1;
}


// ──────────────────────────────────────────────────────────
// manifest.safe 解析
// ──────────────────────────────────────────────────────────

bool Sentinel1Product::parseManifest(const QString& manifestPath) {
    QFile file(manifestPath);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QDomDocument doc;
    const auto manifestBytes=file.readAll();
    if (!doc.setContent(manifestBytes)) { file.close(); return false; }
    file.close();

    // 从目录名推断基本信息 (仅在真实 SAFE 目录时可用)
    QFileInfo fi(manifestPath);
    QString baseName = fi.dir().dirName();
    S1FileNameInfo info = parseS1FileName(baseName);
    bool fromRealSafe = baseName.endsWith(".SAFE", Qt::CaseInsensitive)
                        || QFileInfo::exists(fi.dir().absolutePath() + "/measurement");

    if (fromRealSafe || mProductType == SarProductType::Unknown) {
        mSensorType      = QStringLiteral("Sentinel-1");
        mMissionId        = info.missionId;
        mAcquisitionMode  = info.mode;
        mProductId        = baseName;
        mProductType      = (info.productType == "SLC") ? SarProductType::SLC
                          : (info.productType.startsWith("GRD", Qt::CaseInsensitive))
                            ? SarProductType::GRD
                          : mProductType;

        // 从文件名解析采集时间
        // 过滤空段 (SLC 文件名 SLC__1SDV 产生空字符串)
        QStringList parts;
        for (const QString& p : baseName.split('_')) {
            if (!p.isEmpty()) parts.append(p);
        }
        if (parts.size() >= 5) {
            QDateTime st = QDateTime::fromString(parts[4], "yyyyMMddTHHmmss");
            if (st.isValid())
                mSensorInfo.acquisitionStart = st;
            mSensorInfo.acquisitionStart.setTimeSpec(Qt::UTC);
        }
        // 极化
        if (info.polarization.size() >= 2) {
            QString abbr = info.polarization.right(2).toUpper();
            mPolarizations.clear();
            if (abbr == "DV")      mPolarizations = QStringList{"VV", "VH"};
            else if (abbr == "DH") mPolarizations = QStringList{"HH", "HV"};
            else if (abbr == "SH") mPolarizations = QStringList{"HH"};
            else if (abbr == "SV") mPolarizations = QStringList{"VV"};
            mSensorInfo.polarizations = mPolarizations;
        }
        // 轨道号
        if (parts.size() >= 7) {
            mOrbitNumberAbs = parts[6].toInt();
            mOrbitNumberRel = s1RelativeOrbit(mOrbitNumberAbs);
            mSensorInfo.absoluteOrbit = mOrbitNumberAbs;
            mSensorInfo.relativeOrbit = mOrbitNumberRel;
            mSensorInfo.orbitDirection = (mOrbitNumberRel % 2 == 1)
                ? QStringLiteral("Ascending") : QStringLiteral("Descending");
        }
        // 采样间距在 parseAnnotation() 中从 XML 读取
    }

    // 从 XML 中提取 productType (更可靠)
    QDomElement root = doc.documentElement();
    QDomNodeList nl = root.elementsByTagName("s1sarl1:productType");
    if (nl.isEmpty())
        nl = root.elementsByTagName("productType");
    if (!nl.isEmpty()) {
        QString pt = nl.at(0).toElement().text().trimmed();
        if (!pt.isEmpty())
            mProductType = sarProductTypeFromString(pt);
    }

    // acquisition mode — 从 XML 读取 (优于文件名推断)
    nl = root.elementsByTagName("s1sarl1:mode");
    if (nl.isEmpty())
        nl = root.elementsByTagName("mode");
    if (!nl.isEmpty()) {
        QString mode = nl.at(0).toElement().text().trimmed().toUpper();
        if (!mode.isEmpty()) mAcquisitionMode = mode;
    }

    // 极化 — 遍历全部 transmitterReceiverPolarisation 元素
    // (双极化产品有多个，每个包含单一极化如 "VV" 或 "VH")
    nl = root.elementsByTagName("s1sarl1:transmitterReceiverPolarisation");
    if (nl.isEmpty())
        nl = root.elementsByTagName("transmitterReceiverPolarisation");
    mPolarizations.clear();
    for (int i = 0; i < nl.size(); ++i) {
        QString ps = nl.at(i).toElement().text().trimmed();
        if (!ps.isEmpty() && !mPolarizations.contains(ps))
            mPolarizations.append(ps);
    }
    if (mPolarizations.isEmpty()) {
        if (info.polarization.contains("DV"))
            mPolarizations = QStringList{"VV", "VH"};
        else if (info.polarization.contains("DH"))
            mPolarizations = QStringList{"HH", "HV"};
        else if (info.polarization.contains("SH"))
            mPolarizations = QStringList{"HH"};
        else if (info.polarization.contains("SV"))
            mPolarizations = QStringList{"VV"};
    }

    const auto period=s1meta::SafePeriod::read(manifestBytes);
    mAcquisitionStart=s1meta::SafePeriod::utc(period.start);
    mAcquisitionStop=s1meta::SafePeriod::utc(period.stop);

    // 填充 sensorInfo
    mSensorInfo.sensorType      = mSensorType;
    mSensorInfo.missionId       = mMissionId;
    mSensorInfo.acquisitionMode = mAcquisitionMode;
    mSensorInfo.productType     = mProductType;
    mSensorInfo.productId       = mProductId;
    mSensorInfo.originalPath    = fi.dir().absolutePath();
    mSensorInfo.manifestPath    = manifestPath;
    if (mAcquisitionStart.isValid())
        mSensorInfo.acquisitionStart = mAcquisitionStart;
    mSensorInfo.polarizations   = mPolarizations;
    mSensorInfo.annotationDir   = fi.dir().absolutePath() + "/annotation";
    mSensorInfo.measurementDir  = fi.dir().absolutePath() + "/measurement";

    // 波长/频率/间距 在 parseAnnotation() 中从 XML 读取，由 finalizeSensorInfo() 汇总
    return true;
}

// ──────────────────────────────────────────────────────────
// annotation XML 解析 (轨道/多普勒/几何)
// ──────────────────────────────────────────────────────────

bool Sentinel1Product::parseAnnotationFromReader(SlcAnnotationReader& reader)
{
    auto *outAnnotation = &mAnnotation;
    auto *outAnnotationsMap = &mAnnotationsBySwath;
    SlcAnnotation ann = reader.readAll();

    QString swathName = ann.identity.swath.toUpper();
    if (swathName.isEmpty()) return false;

    if (!ann.identity.passDirection.isEmpty()) {
        // XML 值为混合大小写 ("Ascending"), 必须大小写不敏感比较
        // (旧实现全大写比较永不匹配 → 升降轨回退误判, 2026-08 实测)
        const QString p = ann.identity.passDirection;
        if (p.compare(QStringLiteral("ASCENDING"), Qt::CaseInsensitive) == 0)
            mSensorInfo.orbitDirection = QStringLiteral("Ascending");
        else if (p.compare(QStringLiteral("DESCENDING"), Qt::CaseInsensitive) == 0)
            mSensorInfo.orbitDirection = QStringLiteral("Descending");
    }
    if (ann.identity.absoluteOrbitNumber > 0) {
        mOrbitNumberAbs = ann.identity.absoluteOrbitNumber;
        mOrbitNumberRel = s1RelativeOrbit(mOrbitNumberAbs);
    }
    if (!ann.dopplerEstimates.isEmpty() && !ann.dopplerEstimates[0].dataDcPoly.isEmpty())
        mDoppler.centroid = ann.dopplerEstimates[0].dataDcPoly[0];
    if (mOrbitVectors.isEmpty() && !ann.orbitList.isEmpty()) {
        for (const auto& ov : ann.orbitList) {
            OrbitStateVector sv;
            sv.subMsUs=ov.subMsUs; sv.utcTime = ov.utcTime; sv.relativeTime = ov.relativeTime;
            sv.x = ov.posX; sv.y = ov.posY; sv.z = ov.posZ;
            sv.vx = ov.velX; sv.vy = ov.velY; sv.vz = ov.velZ;
            mOrbitVectors.append(sv);
        }
    }
    double nearRange = ann.slantRangeTime * 299792458.0 / 2.0;
    mSensorInfo.nearRange = nearRange;
    mParsedNearRangeBySwath[swathName] = nearRange;
    // The annotated time interval defines the actual output raster grid.
    const double lineRate=ann.azimuthTimeInterval>0?1./ann.azimuthTimeInterval:ann.azimuthFrequency;
    if (lineRate > 0) {
        mSensorInfo.prf = lineRate;
        mParsedAzimuthFreqBySwath[swathName] = lineRate;
    }
    if (ann.incidenceAngleMidSwath > 1.0) {
        mSensorInfo.incidenceAngleMid = ann.incidenceAngleMidSwath;
        mParsedIncidenceMidBySwath[swathName] = ann.incidenceAngleMidSwath;
    }
    if (ann.linesPerBurst > 0) {
        mParsedLinesPerBurst = ann.linesPerBurst;
        mParsedLinesPerBurstBySwath[swathName] = ann.linesPerBurst;
    }
    if (ann.samplesPerBurst > 0) {
        mParsedSamplesPerBurst = ann.samplesPerBurst;
        mParsedSamplesPerBurstBySwath[swathName] = ann.samplesPerBurst;
    }
    mParsedRangeSamples = mParsedSamplesPerBurst;

    {
        QVector<int> bStarts; QVector<QDateTime> bTimes; QVector<qint64> bOffsets;
        QVector<double> bAnxTimes; QVector<qint64> bAbsIds; QVector<QDateTime> bSensingTimes;
        for (const auto& bd : ann.burstList) {
            // TIFF byteOffset includes the IFD and strip tables. GDAL and SDR
            // address decoded rows, starting at zero in the first burst.
            const int fl = int(bStarts.size()) * ann.linesPerBurst;
            bStarts.append(fl); bOffsets.append(bd.byteOffset);
            bTimes.append(bd.azimuthTime);
            bAnxTimes.append(bd.azimuthAnxTime);
            bAbsIds.append(bd.burstIdAbsolute);
            bSensingTimes.append(bd.sensingTime);
        }
        mParsedBurstStartsBySwath[swathName] = bStarts;
        mParsedBurstTimesBySwath[swathName] = bTimes;
        mParsedBurstByteOffsetsBySwath[swathName] = bOffsets;
        mParsedBurstAnxTimesBySwath[swathName] = bAnxTimes;
        mParsedBurstAbsIdsBySwath[swathName] = bAbsIds;
        mParsedBurstSensingTimesBySwath[swathName] = bSensingTimes;
    }
    if (ann.radarFrequency > 1e8) {
        mSensorInfo.centerFreq = ann.radarFrequency;
        mSensorInfo.wavelength = 299792458.0 / ann.radarFrequency;
    }
    const bool grdProduct = ann.identity.productType.startsWith("GRD", Qt::CaseInsensitive);
    if (grdProduct) {
        mSensorInfo.rangeSpacing = ann.rangePixelSpacing;
        mParsedRangeSpacingBySwath[swathName] = ann.rangePixelSpacing;
    } else if (ann.rangeSamplingRate > 1e6) {
        double rs = 299792458.0 / (2.0 * ann.rangeSamplingRate);
        mSensorInfo.rangeSpacing = rs;
        mParsedRangeSpacingBySwath[swathName] = rs;
    }
    if (ann.azimuthPixelSpacing > 0.1)
        mSensorInfo.azimuthSpacing = ann.azimuthPixelSpacing;
    if (!ann.azimuthFmRates.isEmpty() && !ann.azimuthFmRates[0].polynomial.isEmpty())
        mParsedAzimuthFmRateBySwath[swathName] = ann.azimuthFmRates[0].polynomial[0];
    if (ann.azimuthSteeringRate != 0.0)
        mParsedAzimuthSteeringRateBySwath[swathName] = ann.azimuthSteeringRate;
    mSensorInfo.rangeSamples = grdProduct ? ann.numberOfSamples : ann.samplesPerBurst;
    mSensorInfo.azimuthSamples = grdProduct ? ann.numberOfLines : ann.linesPerBurst;
    if(grdProduct) {
        // Ground spacing cannot be added to the near slant range.
        mSensorInfo.farRange = 0;
        for(const auto &point : ann.geolocationGrid)
            if(point.pixel==ann.numberOfSamples-1 && point.slantRangeTime>0) {
                mSensorInfo.farRange = point.slantRangeTime * 149896229.0;
                break;
            }
    } else if (mSensorInfo.nearRange > 0 && mSensorInfo.rangeSamples > 0 && mSensorInfo.rangeSpacing > 0)
        mSensorInfo.farRange = mSensorInfo.nearRange
            + (mSensorInfo.rangeSamples - 1) * mSensorInfo.rangeSpacing;
    mSensorInfo.relativeOrbit = mOrbitNumberRel;
    mSensorInfo.absoluteOrbit = mOrbitNumberAbs;
    if (mSensorInfo.orbitDirection.isEmpty())
        mSensorInfo.orbitDirection = (mOrbitNumberRel % 2 == 1)
            ? QStringLiteral("Ascending") : QStringLiteral("Descending");
    mSensorInfo.orbitStateVectors = mOrbitVectors;
    mSensorInfo.doppler = mDoppler;
    // Band times belong to the annotation. Aggregate only after all bands are read.

    qDebug() << QStringLiteral("[S1Product:stream] swath=%1 nr=%2 aziFreq=%3 bursts=%4 fmRate=%5")
        .arg(swathName).arg(nearRange, 0, 'f', 1)
        .arg(ann.azimuthFrequency, 0, 'f', 2).arg(ann.burstList.size())
        .arg(mParsedAzimuthFmRateBySwath.value(swathName, 0.0), 0, 'f', 1);

    // 缓存第一个 annotation (用于旧兼容)
    if (outAnnotation && outAnnotation->identity.swath.isEmpty())
        *outAnnotation = ann;
    // 按波段存储
    if (outAnnotationsMap && !ann.identity.swath.isEmpty())
        (*outAnnotationsMap)[ann.identity.swath + QStringLiteral("/") + ann.identity.polarization] = ann;

    return true;
}

bool Sentinel1Product::parseAnnotationStream(const QString& annotationPath)
{
    SlcAnnotationReader reader;
    if (!reader.open(annotationPath)) {
        qWarning() << "[S1Product] SlcAnnotationReader open failed:" << annotationPath;
        return false;
    }
    return parseAnnotationFromReader(reader);
}

// ──────────────────────────────────────────────────────────
// 汇总传感器级元数据 (在所有 annotation XML 解析后调用)
// 解决 last-swath-wins 问题：使用中间子条带 (IW2) 作为代表值
// ──────────────────────────────────────────────────────────

void Sentinel1Product::finalizeSensorInfo()
{
    if(mAcquisitionStart.isValid()&&mAcquisitionStop.isValid()){
        mSensorInfo.acquisitionStart=mAcquisitionStart;
        mSensorInfo.acquisitionStop=mAcquisitionStop;
    }else{
        QDateTime first,last;
        for(const auto& a:mAnnotationsBySwath){
            auto from=a.identity.startTime,to=a.identity.stopTime;
            if(!from.isValid()||!to.isValid()||to<from)continue;
            if(!first.isValid()||from<first)first=from;
            if(!last.isValid()||to>last)last=to;
        }
        if(first.isValid()){mSensorInfo.acquisitionStart=first;mSensorInfo.acquisitionStop=last;}
    }
    // 选择中间子条带作为传感器级代表（IW模式优先IW2, 否则取第一个可用）
    QStringList preferred = {"IW2", "IW1", "IW3"};
    QString repSwath;
    for (const QString& s : preferred) {
        if (mParsedNearRangeBySwath.contains(s)) { repSwath = s; break; }
    }
    if (repSwath.isEmpty()) {
        // 无子条带信息 (非TOPS模式), 保持 parseAnnotation 最后写入的值
        return;
    }

    // 使用代表子条带的值覆盖传感器级字段
    if (mParsedNearRangeBySwath.contains(repSwath))
        mSensorInfo.nearRange = mParsedNearRangeBySwath[repSwath];
    if (mParsedAzimuthFreqBySwath.contains(repSwath))
        mSensorInfo.prf = mParsedAzimuthFreqBySwath[repSwath];
    if (mParsedIncidenceMidBySwath.contains(repSwath))
        mSensorInfo.incidenceAngleMid = mParsedIncidenceMidBySwath[repSwath];
    if (mParsedRangeSpacingBySwath.contains(repSwath))
        mSensorInfo.rangeSpacing = mParsedRangeSpacingBySwath[repSwath];
    if(mProductType==SarProductType::GRD)return;
    if(mParsedSamplesPerBurstBySwath.value(repSwath)>0)
        mSensorInfo.rangeSamples=mParsedSamplesPerBurstBySwath.value(repSwath);
    if(mParsedLinesPerBurstBySwath.value(repSwath)>0)
        mSensorInfo.azimuthSamples=mParsedLinesPerBurstBySwath.value(repSwath);
    // 重算远距: nearRange 被覆盖为 IW2 后, farRange 也要跟着更新
    if (mSensorInfo.nearRange > 0 && mSensorInfo.rangeSamples > 0 && mSensorInfo.rangeSpacing > 0)
        mSensorInfo.farRange = mSensorInfo.nearRange
            + (mSensorInfo.rangeSamples - 1) * mSensorInfo.rangeSpacing;

    // 入射角近/远端: 从 IW1 近距和 IW3 远距计算
    // 使用简化的球面地球模型: cos(inc) = sqrt((H+R)^2 + R^2 - Re^2) / (2*(H+R)*R)
    const double Re = 6371000.0; // 地球平均半径 (m)
    if (mSensorInfo.incidenceAngleNear <= 0 && mParsedNearRangeBySwath.contains("IW1")) {
        double nearR = mParsedNearRangeBySwath["IW1"];
        if (nearR > 0) {
            double orbitH = 693000.0; // S1 approx orbit height (m)
            mSensorInfo.incidenceAngleNear = std::acos(std::max(-1.0, std::min(1.0,
                (orbitH * orbitH + nearR * nearR - Re * Re) / (2.0 * orbitH * nearR)))
                ) * 57.295779513;
        }
    }
    if (mSensorInfo.incidenceAngleFar <= 0 && mParsedNearRangeBySwath.contains("IW3")
        && mParsedSamplesPerBurstBySwath.contains("IW3")) {
        double nearR3 = mParsedNearRangeBySwath["IW3"];
        double rangeSpacing = mParsedRangeSpacingBySwath.value("IW3", mSensorInfo.rangeSpacing);
        int samples3 = mParsedSamplesPerBurstBySwath["IW3"];
        double farR3 = nearR3 + (samples3 - 1) * rangeSpacing;
        double orbitH = 693000.0;
        mSensorInfo.incidenceAngleFar = std::acos(std::max(-1.0, std::min(1.0,
            (orbitH * orbitH + farR3 * farR3 - Re * Re) / (2.0 * orbitH * farR3)))
            ) * 57.295779513;
    }

    // 回退: 仍为0则用 mid±5°
    if (mSensorInfo.incidenceAngleNear <= 0 && mSensorInfo.incidenceAngleMid > 0)
        mSensorInfo.incidenceAngleNear = mSensorInfo.incidenceAngleMid - 5.0;
    if (mSensorInfo.incidenceAngleFar <= 0 && mSensorInfo.incidenceAngleMid > 0)
        mSensorInfo.incidenceAngleFar = mSensorInfo.incidenceAngleMid + 5.0;
}
