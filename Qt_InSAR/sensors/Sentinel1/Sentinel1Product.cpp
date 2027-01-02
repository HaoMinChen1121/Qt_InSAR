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
// ──────────────────────────────────────────────────────────
// 构造/析构
// ──────────────────────────────────────────────────────────

Sentinel1Product::Sentinel1Product()  = default;
Sentinel1Product::~Sentinel1Product() { close(); }

void Sentinel1Product::close() {
    mIsOpen = false;
    mBands.clear();
    mSensorInfo=SarSensorInfo{};mAnnotationsBySwath.clear();
    mAcquisitionStart={};mAcquisitionStop={};
    mOrbitVectors.clear();
    mProductType = SarProductType::Unknown;
    mOriginalPath.clear();
    mPreviewPath.clear();
    mMissionId.clear();
    mPolarizations.clear();
    mOrbitNumberAbs = 0;
    mOrbitNumberRel = 0;
}

// ──────────────────────────────────────────────────────────
// 打开产品
// ──────────────────────────────────────────────────────────

bool Sentinel1Product::open(const QString& path) {
    close();
    QFileInfo fi(path);

    if (path.endsWith(".zip", Qt::CaseInsensitive))
        return openZip(path);
    if (fi.isDir())
        return openDirectory(path);
    if (fi.fileName() == "manifest.safe") {
        QString dir = fi.absolutePath();
        if (QFileInfo::exists(dir + "/measurement"))
            return openDirectory(dir);
    }
    return false;
}

bool Sentinel1Product::openDirectory(const QString& safDir) {
    mOriginalPath = safDir;

    QString manifestPath = safDir + "/manifest.safe";
    if (!QFileInfo::exists(manifestPath)) {
        // .SAFE 可能嵌套在子目录中
        QDir d(safDir);
        QStringList subs = d.entryList({"*.SAFE"}, QDir::Dirs);
        if (!subs.isEmpty()) {
            QString sub = safDir + "/" + subs.first();
            if (QFileInfo::exists(sub + "/manifest.safe"))
                return openDirectory(sub);
        }
        return false;
    }

    if (!parseManifest(manifestPath))
        return false;

    // 解析 annotation 获取轨道/多普勒
    QString annDir = safDir + "/annotation";
    QStringList xmls;
    if (annDir.startsWith("/vsizip/")) {
        char** entries = VSIReadDir(annDir.toUtf8().constData());
        if (entries) {
            for (int i = 0; entries[i]; ++i) {
                QString f = QString::fromUtf8(entries[i]);
                if (f.endsWith(".xml", Qt::CaseInsensitive))
                    xmls.append(f);
            }
            CSLDestroy(entries);
        }
    } else if (QFileInfo::exists(annDir)) {
        QDir ad(annDir);
        xmls = ad.entryList({"*.xml"}, QDir::Files, QDir::Name);
    }
    qDebug() << "[S1Product] annotation XMLs found:" << xmls.size() << xmls;
    for (const QString& f : xmls) {
        if (!f.contains("calibration", Qt::CaseInsensitive)) {
            qDebug() << "[S1Product:stream] parsing:" << f;
            parseAnnotationStream(annDir + "/" + f);
        }
    }

    // 扫描 measurement 目录
    discoverMeasurementFiles(safDir + "/measurement");

    // 汇总传感器级元数据 (避免last-swath覆盖问题)
    finalizeSensorInfo();

    // 预览图
    QString prevDir = safDir + "/preview";
    if (QFileInfo::exists(prevDir)) {
        QDir pd(prevDir);
        QStringList imgs = pd.entryList({"*.png", "*.jpg", "*.jpeg"},
            QDir::Files);
        if (!imgs.isEmpty())
            mPreviewPath = prevDir + "/" + imgs.first();
    }

    mIsOpen = true;
    return true;
}

// ──────────────────────────────────────────────────────────
// 波段发现
// ──────────────────────────────────────────────────────────

void Sentinel1Product::discoverMeasurementFiles(const QString& measurementDir) {
    mBands.clear();

    // /vsizip 路径用 VSI, 普通路径用 QDir
    QStringList tifFiles;
    if (measurementDir.startsWith("/vsizip/")) {
        char** entries = VSIReadDir(measurementDir.toUtf8().constData());
        if (entries) {
            for (int i = 0; entries[i]; ++i)
                tifFiles.append(QString::fromUtf8(entries[i]));
            CSLDestroy(entries);
        }
    } else if (QFileInfo::exists(measurementDir)) {
        QDir d(measurementDir);
        tifFiles = d.entryList({"*.tiff", "*.tif"}, QDir::Files);
    }

    for (const QString& tf : tifFiles) {
        SarBandDescriptor b;
        b.rasterPath = measurementDir + "/" + tf;
        b.index = mBands.size();

        // 产品类型决定数据格式，避免逐个 GDALOpen（/vsizip 解压开销）
        b.isComplex = (mProductType == SarProductType::SLC);
        b.dataType  = b.isComplex ? QStringLiteral("CInt16")
                                  : QStringLiteral("UInt16");

        // 从文件名推断极化和子条带
        S1FileNameInfo info = parseS1FileName(tf);
        if (info.polarization.size() == 2)
            b.polarization = info.polarization.toUpper();
        b.subSwath = info.subSwath.toUpper();

        // 兜底: 从文件名关键字推断极化
        if (b.polarization.isEmpty()) {
            QString l = tf.toLower();
            if (l.contains("-vv"))       b.polarization = "VV";
            else if (l.contains("-vh"))   b.polarization = "VH";
            else if (l.contains("-hh"))   b.polarization = "HH";
            else if (l.contains("-hv"))   b.polarization = "HV";
        }

        // 传入 burst 信息 (每子条带独立)
        b.linesPerBurst   = mParsedLinesPerBurstBySwath.value(b.subSwath, mParsedLinesPerBurst);
        b.burstCount      = b.linesPerBurst > 0
                          ? mParsedBurstStartsBySwath.value(b.subSwath, mParsedBurstStarts).size() : 0;
        b.burstStartLines = mParsedBurstStartsBySwath.value(b.subSwath, mParsedBurstStarts);
        b.burstAzimuthTimes = mParsedBurstTimesBySwath.value(b.subSwath, mParsedBurstAzimuthTimes);
        b.burstByteOffsets     = mParsedBurstByteOffsetsBySwath.value(b.subSwath, mParsedBurstByteOffsets);
        b.burstAzimuthAnxTimes = mParsedBurstAnxTimesBySwath.value(b.subSwath, QVector<double>());
        b.burstAbsoluteIds     = mParsedBurstAbsIdsBySwath.value(b.subSwath, QVector<qint64>());
        b.burstSensingTimes    = mParsedBurstSensingTimesBySwath.value(b.subSwath, QVector<QDateTime>());
        b.samplesPerBurst   = mParsedSamplesPerBurstBySwath.value(b.subSwath, mParsedSamplesPerBurst);
        b.nearRange         = mParsedNearRangeBySwath.value(b.subSwath, 0.0);
        b.rangeSpacing      = mSensorInfo.rangeSpacing;  // 所有 IW 共享
        b.azimuthFmRate      = mParsedAzimuthFmRateBySwath.value(b.subSwath, 0.0);
        b.azimuthSteeringRate = mParsedAzimuthSteeringRateBySwath.value(b.subSwath, 0.0);
        b.azimuthFrequency    = mParsedAzimuthFreqBySwath.value(b.subSwath, 0.0);
        b.azimuthSpacing     = mSensorInfo.azimuthSpacing;  // 所有 IW 共享
        qDebug() << QStringLiteral("[S1Product] band %1 L=%2 bursts=%3 aziFreq=%4 Hz fmRate=%5 steerRate=%6")
            .arg(b.subSwath).arg(b.linesPerBurst).arg(b.burstCount)
            .arg(b.azimuthFrequency, 0, 'f', 2)
            .arg(b.azimuthFmRate, 0, 'f', 1)
            .arg(b.azimuthSteeringRate, 0, 'f', 3);

        // 填充 burst 时间范围
        if (!b.burstAzimuthTimes.isEmpty()) {
            b.burstTimeStart = b.burstAzimuthTimes.first();
            b.burstTimeStop  = b.burstAzimuthTimes.last();
        }
        // 填充 rasterSize (TOPSAR: burst尺寸; 非TOPSAR: 全图)
        if (b.burstCount > 0 && b.samplesPerBurst > 0 && b.linesPerBurst > 0)
            b.rasterSize = QSize(b.samplesPerBurst, b.linesPerBurst * b.burstCount);
        else if (mSensorInfo.rangeSamples > 0 && mSensorInfo.azimuthSamples > 0)
            b.rasterSize = QSize(mSensorInfo.rangeSamples, mSensorInfo.azimuthSamples);

        mBands.append(b);
    }

    // 按极化 + 子条带排序
    std::sort(mBands.begin(), mBands.end(),
        [](const SarBandDescriptor& a, const SarBandDescriptor& b) {
            if (a.polarization != b.polarization)
                return a.polarization < b.polarization;
            return a.subSwath < b.subSwath;
        });
    for (int i = 0; i < mBands.size(); ++i)
        mBands[i].index = i;
}

QList<SarBandDescriptor> Sentinel1Product::bandsByPolarization(
        const QString& pol) const {
    QList<SarBandDescriptor> result;
    for (const auto& b : mBands) {
        if (b.polarization.compare(pol, Qt::CaseInsensitive) == 0)
            result.append(b);
    }
    return result;
}

// ──────────────────────────────────────────────────────────
// 复数数据读取
// ──────────────────────────────────────────────────────────

QVector<std::complex<float>> Sentinel1Product::readComplexSamples(
        int bandIndex, int x0, int y0, int w, int h) {
    QVector<std::complex<float>> data;
    if (bandIndex < 0 || bandIndex >= mBands.size())
        return data;

    const SarBandDescriptor& b = mBands[bandIndex];
    GDALDatasetH hDS = GDALOpen(b.rasterPath.toUtf8().constData(), GA_ReadOnly);
    if (!hDS) return data;

    data.resize(w * h);
    CPLErr err = GDALRasterIO(GDALGetRasterBand(hDS, 1), GF_Read,
        x0, y0, w, h, reinterpret_cast<CFloat32*>(data.data()), w, h, GDT_CFloat32, 0, 0);
    GDALClose(hDS);

    if (err != CE_None)
        data.clear();
    return data;
}

// ──────────────────────────────────────────────────────────
// 文件名解析
// ──────────────────────────────────────────────────────────

Sentinel1Product::S1FileNameInfo Sentinel1Product::parseS1FileName(
        const QString& fileName) {
    S1FileNameInfo info;
    QString base = QFileInfo(fileName).completeBaseName();

    // SAFE 目录名: S1A_IW_SLC__1SDV_2023...
    if (base.startsWith("S1", Qt::CaseInsensitive) && base.contains('_')) {
        QStringList parts = base.split('_', Qt::SkipEmptyParts);
        if (parts.size() >= 4) {
            info.missionId    = parts[0].toUpper();
            info.mode         = parts[1].toUpper();
            info.productType  = parts[2].toUpper();
            if (parts.size() >= 5)
                info.resolution = parts[3].toUpper();
            if (parts.size() >= 6) {
                info.polarization = parts[4].toUpper();
                // 1SDV → DV, 1SDH → DH, 1SSH → SH, 1SSV → SV
                if (info.polarization.size() >= 3)
                    info.polarization = info.polarization.right(2);
            }
        }
    }
    // measurement 文件名: s1a-iw1-slc-vv-...
    else if (base.startsWith("s1", Qt::CaseInsensitive) && base.contains('-')) {
        QStringList parts = base.split('-', Qt::SkipEmptyParts);
        if (parts.size() >= 4) {
            info.missionId    = parts[0].toUpper();
            info.subSwath     = parts[1].toUpper();
            info.productType  = parts[2].toUpper();
            info.polarization = parts[3].toUpper();
        }
    }

    return info;
}
