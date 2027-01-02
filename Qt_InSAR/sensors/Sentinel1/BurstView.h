#ifndef BURSTVIEW_H
#define BURSTVIEW_H

#include "sensors/Sentinel1/BurstInfo.h"
#include "io/GeoTIFF/GdalSlcReader.h"

#include <complex>

// ═══════════════════════════════════════════════════════════
//  逻辑 Burst 视图: 原始 Raster Dataset + BurstInfo + 坐标偏移
//  语义 = 窗口读取, 不是已加载到内存的 burst 数据块 —
//  readWindow 内部仅做 sourceY = firstLine + y0 的偏移转调,
//  零数据复制, 原始文件始终 GA_ReadOnly 打开
// ═══════════════════════════════════════════════════════════
class BurstView {
public:
    BurstView() = default;
    ~BurstView() { close(); }

    BurstView(const BurstView&) = delete;
    BurstView& operator=(const BurstView&) = delete;

    // rasterPath: /vsizip/xxx.zip/.../iw2-vv.tiff 或本地路径
    bool open(const QString& rasterPath, const BurstInfo& burst);
    void close();
    bool isOpen() const { return mReader.isOpen(); }

    // 视图内坐标 (x0,y0 相对 burst 左上角), 输出 complex<float>
    bool readWindow(int x0, int y0, int w, int h, std::complex<float>* dst);

    int width() const { return mRasterWidth; }    // 栅格宽度 (= samples)
    int height() const { return mInfo.lines; }    // burst 行数
    const BurstInfo& info() const { return mInfo; }
    QString rasterPath() const { return mRasterPath; }

    // 源数据格式名 (GDALGetDataTypeName), sidecar 记录用: "CInt16"/"CFloat32"/...
    QString sourceDataType() const;

private:
    GdalSlcReader mReader;
    BurstInfo    mInfo;
    QString      mRasterPath;
    int          mRasterWidth = 0;
    int          mRasterHeight = 0;
};

#endif // BURSTVIEW_H
