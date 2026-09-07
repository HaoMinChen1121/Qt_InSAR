#ifndef BURSTEXTRACTPRODUCT_H
#define BURSTEXTRACTPRODUCT_H

#include "dataaccess/ISarProduct.h"
#include "dataaccess/impl/GdalSlcReader.h"

#include <QString>
#include <QVector>

// ═══════════════════════════════════════════════════════════
//  Burst 提取工件产品: 把 BurstExtractor 输出的独立 burst TIFF
//  + sidecar JSON 还原成可配准的单 burst ISarProduct
//  元数据来源: 同名 .json (productType=="BurstExtract"),
//    含 burst/orbit/sensor 三段 (提取时从原始 SAFE/qsar 落盘)
//  文件名约定: {role}_{date}_{SW}_{POL}_B{NN}.tif → 解析 subSwath/pol
// ═══════════════════════════════════════════════════════════
class BurstExtractProduct : public ISarProduct {
public:
    BurstExtractProduct() = default;

    bool open(const QString& path) override;
    void close() override;
    bool isOpen() const override { return mReader.isOpen(); }

    SarProductType productType() const override { return SarProductType::SLC; }
    QString sensorType() const override;
    QString productId() const override { return mBaseName; }
    QString acquisitionMode() const override;

    QList<SarBandDescriptor> bands() const override { return {mBand}; }
    QList<SarBandDescriptor> bandsByPolarization(const QString& pol) const override;
    int bandCount() const override { return mBand.burstCount > 0 ? 1 : 0; }

    SarSensorInfo sensorInfo() const override { return mSensorInfo; }
    QList<OrbitStateVector> orbitStateVectors() const override { return mOrbitVectors; }
    DopplerInfo dopplerCentroid() const override { return {}; }

    QString previewImagePath() const override { return QString(); }
    QString originalPath() const override { return mPath; }

    // 从 sidecar 构造的最小 annotation (dopplerEstimates 供干涉图
    // 解析差分多普勒旋转提取 — InterferogramServiceImpl 零修改)
    SlcAnnotation annotation() const override { return mAnnotation; }
    QMap<QString, SlcAnnotation> allAnnotations() const override;

    QVector<std::complex<float>> readComplexSamples(
        int bandIndex, int x0, int y0, int w, int h) override;

private:
    QString   mPath;
    QString   mBaseName;
    SarBandDescriptor mBand;
    SarSensorInfo mSensorInfo;
    QList<OrbitStateVector> mOrbitVectors;
    SlcAnnotation mAnnotation;
    GdalSlcReader mReader;
};

#endif // BURSTEXTRACTPRODUCT_H
