#ifndef SENTINELDATAREADER_H
#define SENTINELDATAREADER_H

#include "core/Cache/BurstCacheSoA.h"
#include "io/ISarProduct.h"
#include <QString>
#include <QVector>
#include <vector>
#include <complex>

class SentinelDataReader {
public:
    SentinelDataReader() = default;
    ~SentinelDataReader();

    SentinelDataReader(const SentinelDataReader&) = delete;
    SentinelDataReader& operator=(const SentinelDataReader&) = delete;

    // 打开 ZIP 内的 Sentinel-1 SLC TIFF
    // zipPath:  ZIP 文件系统路径
    // entryName: ZIP 内 TIFF 路径 (如 "S1A_xxx.SAFE/measurement/iw1-vv.tiff")
    bool open(const QString& zipPath, const QString& entryName,
              const SarBandDescriptor& band);
    void close();
    bool isOpen() const { return !mCaches.empty() || mVsiDataset != nullptr; }

    int width() const { return mWidth; }
    int height() const { return mHeight; }

    // SoA burst 数据访问 (供 SincResampler 使用)
    sar::ComplexSoAView burstSoaView(int idx);

    // TOPS deramp: 由 pipeline step 调用，不在 open() 时自动执行
    void derampBurst(int burstIdx, double prf, double kt);
    // 高阶方位相位轮廓旋转 (第十八轮 #2, 4 系数多项式)
    void derampBurstProfile(int burstIdx, const double a[4]);    // 窗口/行/块读取
    bool readWindow(int x0, int y0, int w, int h, std::complex<float>* dst);

    void* datasetHandle() const { return mVsiDataset; }

private:
    QString mMemPath;               // /vsimem/ 路径 (用于清理)
    void* mVsiDataset = nullptr;    // GDAL dataset (仅用于地理参考)
    int mWidth = 0;
    int mHeight = 0;
    int mBurstCount = 0;
    int mLinesPerBurst = 0;
    double mFmRate = 0.0;
    double mSteeringRate = 0.0;
    double mPrf = 0.0;
    double mNearRange = 0.0;      // 距离相关 deramp 几何 (band 描述符)
    double mRangeSpacing = 0.0;

    QVector<int> mBurstStartLines;
    std::vector<BurstCacheSoA> mCaches;
    std::vector<unsigned char> mRawTiff;  // 完整 TIFF (供 GDAL /vsimem/ 地理参考)
};

#endif // SENTINELDATAREADER_H
