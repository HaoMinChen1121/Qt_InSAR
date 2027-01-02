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

bool Sentinel1Product::openZip(const QString& zipPath) {
    qDebug() << "[S1Product] openZip start:" << zipPath;

    QString vsiRoot = "/vsizip/" + zipPath;
    mOriginalPath = zipPath;

    // 从文件名推断基本信息 (ZIP内路径可能不同, 先用文件名兜底)
    QString zipBase = QFileInfo(zipPath).completeBaseName();
    S1FileNameInfo fnInfo = parseS1FileName(zipBase);
    qDebug() << "[S1Product] zipBase:" << zipBase;

    // 查找 .SAFE 根目录
    QString safRoot;
    qDebug() << "[S1Product] VSIReadDir:" << vsiRoot;
    char** entries = VSIReadDir(vsiRoot.toUtf8().constData());
    qDebug() << "[S1Product] VSIReadDir done, entries:" << (entries ? "yes" : "NULL");
    if (entries) {
        for (int i = 0; entries[i]; ++i) {
            QString e = QString::fromUtf8(entries[i]);
            if (e.endsWith(".SAFE", Qt::CaseInsensitive)) {
                safRoot = vsiRoot + "/" + e;
                break;
            }
        }
        CSLDestroy(entries);
    }
    qDebug() << "[S1Product] safRoot:" << safRoot;

    if (safRoot.isEmpty()) {
        // 可能 ZIP 内没有 .SAFE 包装目录，manifest.safe 直接在根
        if (VSIStatExL((vsiRoot + "/manifest.safe").toUtf8().constData(),
                       nullptr, VSI_STAT_EXISTS_FLAG) == 0)
            safRoot = vsiRoot;
    }

    if (safRoot.isEmpty()) {
        qDebug() << "[S1Product] safRoot empty, return false";
        return false;
    }

    // 用文件名信息预设产品类型和元数据
    mSensorType = QStringLiteral("Sentinel-1");
    mMissionId   = fnInfo.missionId;
    mAcquisitionMode = fnInfo.mode;
    mProductId   = zipBase;
    mProductType = (fnInfo.productType == "SLC") ? SarProductType::SLC
                 : (fnInfo.productType.startsWith("GRD", Qt::CaseInsensitive))
                   ? SarProductType::GRD : SarProductType::Unknown;

    // 从文件名解析采集时间和极化
    // 过滤空段 (SLC 文件名有双下划线 SLC__1SDV)
    QStringList zipParts;
    for (const QString& p : zipBase.split('_')) {
        if (!p.isEmpty()) zipParts.append(p);
    }
    if (zipParts.size() >= 5) {
        QDateTime startTime = QDateTime::fromString(zipParts[4], "yyyyMMddTHHmmss");
        startTime.setTimeSpec(Qt::UTC);
        if (startTime.isValid())
            mSensorInfo.acquisitionStart = startTime;
    }
    // 极化: 1SDV → DV → ["VV","VH"]; 1SDH → DH → ["HH","HV"]
    QString polCode = fnInfo.polarization;
    if (polCode.size() >= 2) {
        mPolarizations.clear();
        QString abbr = polCode.right(2).toUpper(); // "DV", "DH", "SH", "SV"
        if (abbr == "DV")      mPolarizations = QStringList{"VV", "VH"};
        else if (abbr == "DH") mPolarizations = QStringList{"HH", "HV"};
        else if (abbr == "SH") mPolarizations = QStringList{"HH"};
        else if (abbr == "SV") mPolarizations = QStringList{"VV"};
        mSensorInfo.polarizations = mPolarizations;
    }

    // 轨道号
    // orbit = parts[6] (after filtering: S1A/IW/SLC/1SDV/date/date/orbit/...)
    if (zipParts.size() >= 7) {
        mOrbitNumberAbs = zipParts[6].toInt();
        mOrbitNumberRel = s1RelativeOrbit(mOrbitNumberAbs);
        mSensorInfo.absoluteOrbit = mOrbitNumberAbs;
        mSensorInfo.relativeOrbit = mOrbitNumberRel;
        if (mSensorInfo.orbitDirection.isEmpty())
            mSensorInfo.orbitDirection = (mOrbitNumberRel % 2 == 1)
                ? QStringLiteral("Ascending") : QStringLiteral("Descending");
    }

    // 通过 VSI 读取 manifest 到临时文件用于 QDomDocument 解析
    QString manifestVsi = safRoot + "/manifest.safe";
    QByteArray xmlData;
    {
        VSILFILE* fp = VSIFOpenExL(manifestVsi.toUtf8().constData(), "rb", TRUE);
        if (!fp) return false;
        VSIStatBufL statBuf;
        if (VSIStatExL(manifestVsi.toUtf8().constData(), &statBuf,
                       VSI_STAT_SIZE_FLAG) == 0)
            xmlData.resize(static_cast<int>(statBuf.st_size));
        if (xmlData.isEmpty()) xmlData.resize(1024 * 1024); // fallback 1MB
        vsi_l_offset nRead = VSIFReadL(xmlData.data(), 1, xmlData.size(), fp);
        VSIFCloseL(fp);
        if (nRead == 0) return false;
        xmlData.resize(static_cast<int>(nRead));
    }

    QString tmpManifest = QDir::tempPath() + "/_s1_manifest.xml";
    QFile tmpf(tmpManifest);
    if (!tmpf.open(QIODevice::WriteOnly)) return false;
    tmpf.write(xmlData);
    tmpf.close();

    bool ok = parseManifest(tmpManifest);
    QFile::remove(tmpManifest);
    qDebug() << "[S1Product] parseManifest:" << (ok ? "OK" : "FAILED");
    if (!ok) return false;

    mOriginalPath = zipPath;

    // 解析 annotation
    QString annDir = safRoot + "/annotation";
    qDebug() << "[S1Product] annotation dir:" << annDir;
    char** annEntries = VSIReadDir(annDir.toUtf8().constData());
    qDebug() << "[S1Product] VSIReadDir annotation done, entries:" << (annEntries ? "yes" : "NULL");
    if (annEntries) {
        int xmlCount = 0;
        for (int i = 0; annEntries[i]; ++i) {
            QString e = QString::fromUtf8(annEntries[i]);
            if (e.endsWith(".xml") && !e.contains("calibration", Qt::CaseInsensitive)) {
                ++xmlCount;
                QString annVsi = annDir + "/" + e;
                qDebug() << "[S1Product]   reading:" << e;
                QByteArray aData;
                {
                    VSILFILE* fp = VSIFOpenExL(annVsi.toUtf8().constData(), "rb", TRUE);
                    if (fp) {
                        VSIStatBufL st;
                        if (VSIStatExL(annVsi.toUtf8().constData(), &st,
                                       VSI_STAT_SIZE_FLAG) == 0)
                            aData.resize(static_cast<int>(st.st_size));
                        if (aData.isEmpty()) aData.resize(1024 * 1024);
                        vsi_l_offset n = VSIFReadL(aData.data(), 1, aData.size(), fp);
                        aData.resize(static_cast<int>(n));
                        VSIFCloseL(fp);
                        qDebug() << "[S1Product]     read" << aData.size() << "bytes";
                    } else {
                        qDebug() << "[S1Product]     VSI open FAILED";
                    }
                }
                if (!aData.isEmpty()) {
                    qDebug() << "[S1Product]     parsing with SlcAnnotationReader...";
                    // 流式解析: 直接从内存数据读取, 无需临时文件
                    SlcAnnotationReader reader;
                    if (reader.openFromData(aData)) {
                        parseAnnotationFromReader(reader);
                        // 按波段缓存: key = "IW1/VH"
                        if (!mAnnotation.identity.swath.isEmpty())
                            mAnnotationsBySwath[mAnnotation.identity.swath + "/" + mAnnotation.identity.polarization] = mAnnotation;
                        qDebug() << "[S1Product]     parsed OK";
                    } else {
                        qDebug() << "[S1Product]     reader.openFromData FAILED";
                    }
                }
            }
        }
        CSLDestroy(annEntries);
        qDebug() << "[S1Product] processed" << xmlCount << "annotation XMLs";
    }
    qDebug() << "[S1Product] annotation parsing done";

    // 扫描 measurement
    qDebug() << "[S1Product] discoverMeasurementFiles:" << (safRoot + "/measurement");
    discoverMeasurementFiles(safRoot + "/measurement");
    qDebug() << "[S1Product] discoverMeasurementFiles done, bands:" << mBands.size();

    // 汇总传感器级元数据 (避免last-swath覆盖问题)
    finalizeSensorInfo();
    qDebug() << "[S1Product] openZip done, wavelengths=" << mSensorInfo.wavelength
             << "prf=" << mSensorInfo.prf << "nearRange=" << mSensorInfo.nearRange;

    // 预览图
    QString prevDir = safRoot + "/preview";
    char** pv = VSIReadDir(prevDir.toUtf8().constData());
    if (pv) {
        for (int i = 0; pv[i]; ++i) {
            QString e = QString::fromUtf8(pv[i]);
            if (e.endsWith(".png", Qt::CaseInsensitive)
                || e.endsWith(".jpg", Qt::CaseInsensitive)
                || e.endsWith(".jpeg", Qt::CaseInsensitive)) {
                mPreviewPath = prevDir + "/" + e;
                break;
            }
        }
        CSLDestroy(pv);
    }

    mIsOpen = true;
    return true;
}
