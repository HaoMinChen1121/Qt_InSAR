#include "sensors/Sentinel1/BurstView.h"

#include <gdal_priv.h>

#include <QDebug>
#include <cstring>

bool BurstView::open(const QString& rasterPath, const BurstInfo& burst)
{
    close();
    if (!mReader.open(rasterPath)) {
        qWarning() << "[BurstView] cannot open raster:" << rasterPath;
        return false;
    }
    mRasterPath = rasterPath;
    mInfo = burst;
    mRasterWidth = mReader.width();
    mRasterHeight = mReader.height();

    if (mInfo.lines <= 0 || mInfo.firstLine < 0) {
        qWarning() << "[BurstView] invalid burst bounds"
                   << "(firstLine=" << mInfo.firstLine << "lines=" << mInfo.lines << ")";
        close();
        return false;
    }
    if (qint64(mInfo.firstLine) + mInfo.lines > mRasterHeight) {
        qWarning() << "[BurstView] burst rows [" << mInfo.firstLine << ","
                   << (mInfo.firstLine + mInfo.lines) << ") exceed raster height"
                   << mRasterHeight;
        close();
        return false;
    }
    // qsar 源的 samples 未知 (0), 以栅格宽度补全; 不一致时以栅格为准并告警
    if (mInfo.samples <= 0) {
        mInfo.samples = mRasterWidth;
    } else if (mInfo.samples != mRasterWidth) {
        qWarning() << "[BurstView] samples mismatch: metadata=" << mInfo.samples
                   << " raster=" << mRasterWidth << " (using raster width)";
        mInfo.samples = mRasterWidth;
    }
    return true;
}

void BurstView::close()
{
    mReader.close();
    mRasterPath.clear();
    mRasterWidth = 0;
    mRasterHeight = 0;
}

bool BurstView::readWindow(int x0, int y0, int w, int h,
                           std::complex<float>* dst)
{
    if (!isOpen() || !dst || w <= 0 || h <= 0) return false;
    if (x0 < 0 || y0 < 0 || x0 + w > mRasterWidth || y0 + h > mInfo.lines)
        return false;
    const int srcRow = mInfo.firstLine + y0;
    if (srcRow < 0 || srcRow + h > mRasterHeight) return false;
    const auto rows = mReader.readBandWindow(0, x0, srcRow, w, h);
    if (rows.size() != static_cast<size_t>(w) * h) return false;
    std::memcpy(dst, rows.data(), rows.size() * sizeof(std::complex<float>));
    return true;
}

QString BurstView::sourceDataType() const
{
    if (!isOpen() || !mReader.datasetHandle()) return QString();
    GDALRasterBandH band = GDALGetRasterBand(
        static_cast<GDALDatasetH>(mReader.datasetHandle()), 1);
    if (!band) return QString();
    return QString::fromLatin1(GDALGetDataTypeName(GDALGetRasterDataType(band)));
}
