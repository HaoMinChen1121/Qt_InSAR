#include "sensors/Sentinel1/SentinelDataReader.h"
#include "domain/SarComplexTypes.h"
#include <gdal_priv.h>
#include <cpl_vsi.h>
#include <QDebug>
#include <QFile>
#include "io/Archive/ZipStore.h"
#include <cstdint>
#include <cstring>
#include <algorithm>

// ── 最小 TIFF IFD 解析: 提取 StripOffsets / StripByteCounts 首值 ──
static bool parseTiffStripOffset(const uint8_t* data, size_t dataSize,
    uint32_t* outFirstStripOff, uint32_t* outStripByteCount,
    uint32_t* outNumStrips, uint32_t* outRowsPerStrip, uint32_t* outWidth)
{
    if (dataSize < 8) return false;

    bool le;
    if      (data[0] == 'I' && data[1] == 'I') le = true;
    else if (data[0] == 'M' && data[1] == 'M') le = false;
    else return false;

    auto r16 = [le](const uint8_t* p) -> uint16_t {
        return le ? (p[0] | (static_cast<uint16_t>(p[1]) << 8))
                  : ((static_cast<uint16_t>(p[0]) << 8) | p[1]);
    };
    auto r32 = [le](const uint8_t* p) -> uint32_t {
        return le
            ? (p[0] | (static_cast<uint32_t>(p[1]) << 8)
            | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24))
            : ((static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
            | (static_cast<uint32_t>(p[2]) << 8) | p[3]);
    };

    if (r16(data + 2) != 42) return false;

    uint32_t ifdOff = r32(data + 4);
    if (ifdOff + 2 > dataSize) return false;

    uint16_t numTags = r16(data + ifdOff);
    const uint8_t* tp = data + ifdOff + 2;

    auto tagVal = [&](const uint8_t* tp, uint32_t* countOut) -> uint32_t {
        uint16_t type  = r16(tp + 2);
        uint32_t count = r32(tp + 4);
        uint32_t val   = r32(tp + 8);
        if (countOut) *countOut = count;
        uint32_t typeSize = (type == 3) ? 2 : (type == 4) ? 4 : 1;
        if (count * typeSize <= 4)
            return val;
        else if (val + count * typeSize <= static_cast<uint32_t>(dataSize))
            return r32(data + val);
        return 0;
    };

    uint32_t stripOff = 0, stripBC = 0, numStrips = 0, rowsPerStrip = 0, imgW = 0;
    for (int i = 0; i < numTags; ++i, tp += 12) {
        if (tp + 12 > data + dataSize) return false;
        uint16_t tag = r16(tp);
        if (tag == 273) stripOff = tagVal(tp, nullptr);
        else if (tag == 279) { stripBC = tagVal(tp, &numStrips); }
        else if (tag == 278) rowsPerStrip = tagVal(tp, nullptr);
        else if (tag == 256) imgW = tagVal(tp, nullptr);
        if (stripOff && stripBC && rowsPerStrip && imgW) break;
    }
    if (!stripOff || !stripBC) return false;

    *outFirstStripOff = stripOff;
    *outStripByteCount = stripBC;
    if (outNumStrips) *outNumStrips = numStrips;
    if (outRowsPerStrip) *outRowsPerStrip = rowsPerStrip;
    if (outWidth) *outWidth = imgW;
    return true;
}

// ═══════════════════════════════════════════════
//  SentinelDataReader
// ═══════════════════════════════════════════════

SentinelDataReader::~SentinelDataReader() { close(); }

bool SentinelDataReader::open(const QString& zipPath, const QString& entryName,
                               const SarBandDescriptor& band)
{
    close();

    // ═══ Step 1: ZIP 解压完整的 TIFF ═══
    const auto archive = ZipStore::open(zipPath);
    const auto entry = archive ? archive->findEntry(entryName) : nullptr;
    if (!entry || entry->name != entryName)
        return false;
    mRawTiff = archive->readEntry(*entry);
    if (mRawTiff.empty()) {
        qWarning() << "[SDR] readZipEntry failed:" << zipPath << entryName;
        return false;
    }

    // ═══ Step 2: 解析 TIFF IFD → 获取 strip 偏移 ═══
    uint32_t firstStripOff = 0, stripByteCount = 0, numStrips = 0, rowsPerStrip = 0, tiffW = 0;
    if (!parseTiffStripOffset(mRawTiff.data(), mRawTiff.size(),
            &firstStripOff, &stripByteCount, &numStrips, &rowsPerStrip, &tiffW)) {
        qWarning() << "[SDR] TIFF IFD parse failed";
        close();
        return false;
    }
    qDebug() << "[SDR] TIFF layout: strips=" << numStrips
             << "rowsPerStrip=" << rowsPerStrip
             << "stripByteCount=" << stripByteCount
             << "tiffWidth=" << tiffW
             << "expectedRowBytes=" << (tiffW * 4);

    // ═══ Step 3: /vsimem/ → GDAL 读宽/高/地理参考 ═══
    mMemPath = QString("/vsimem/_sdr_%1.tif").arg(
        reinterpret_cast<quintptr>(this), 0, 16);
    VSIFCloseL(VSIFileFromMemBuffer(mMemPath.toUtf8().constData(),
        mRawTiff.data(), mRawTiff.size(), FALSE));

    mVsiDataset = GDALOpenShared(mMemPath.toUtf8().constData(), GA_ReadOnly);
    if (!mVsiDataset) {
        qWarning() << "[SDR] GDALOpenShared /vsimem/ failed";
        VSIUnlink(mMemPath.toUtf8().constData());
        mMemPath.clear();
        return false;
    }
    mWidth  = GDALGetRasterXSize(static_cast<GDALDatasetH>(mVsiDataset));
    mHeight = GDALGetRasterYSize(static_cast<GDALDatasetH>(mVsiDataset));

    mBurstCount    = band.burstCount;
    mLinesPerBurst = band.linesPerBurst;
    mBurstStartLines = band.burstStartLines;
    mFmRate        = band.azimuthFmRate;
    mSteeringRate  = band.azimuthSteeringRate;
    mPrf           = band.azimuthFrequency;
    mNearRange     = band.nearRange;
    mRangeSpacing  = band.rangeSpacing;

    if (mBurstCount <= 0) return true;

    // ═══ Step 4: 直接 strip → CInt16→SoA, 切分 burst ═══
    mCaches.resize(mBurstCount);
    for (int b = 0; b < mBurstCount; ++b) {
        int row0 = b * mLinesPerBurst;
        int burstH = mLinesPerBurst;
        if (b == mBurstCount - 1)
            burstH = mHeight - row0;
        if (burstH <= 0 || row0 < 0 || row0 + burstH > mHeight) {
            qWarning() << "[SDR] Invalid burst bounds" << b; continue;
        }

        size_t burstOff = static_cast<size_t>(firstStripOff)
                        + static_cast<size_t>(row0) * stripByteCount;
        if (burstOff + static_cast<size_t>(burstH) * stripByteCount > mRawTiff.size()) {
            qWarning() << "[SDR] Strip OOB burst" << b; continue;
        }

        mCaches[b].loadFromRawStrips(mRawTiff.data() + burstOff, mWidth, burstH);
        // deramp 由 pipeline step (TOPSARDeramp) 显式调用, 不在此处自动执行
    }

    qDebug() << "[SDR] Loaded" << mBurstCount << "bursts" << mWidth << "x" << mHeight;
    return true;
}

void SentinelDataReader::close()
{
    mCaches.clear();
    if (mVsiDataset) {
        GDALClose(static_cast<GDALDatasetH>(mVsiDataset));
        mVsiDataset = nullptr;
    }
    if (!mMemPath.isEmpty()) {
        VSIUnlink(mMemPath.toUtf8().constData());
        mMemPath.clear();
    }
    mWidth = mHeight = 0;
    mBurstCount = mLinesPerBurst = 0;
    mBurstStartLines.clear();
    mRawTiff.clear();
    mRawTiff.shrink_to_fit();
}

sar::ComplexSoAView SentinelDataReader::burstSoaView(int idx)
{
    sar::ComplexSoAView empty{};
    if (idx < 0 || idx >= mBurstCount) return empty;
    if (!mCaches[idx].isLoaded()) return empty;
    return mCaches[idx].soaView();
}

void SentinelDataReader::derampBurst(int burstIdx, double prf, double kt)
{
    if (burstIdx < 0 || burstIdx >= static_cast<int>(mCaches.size())) return;
    if (!mCaches[burstIdx].isLoaded()) return;
    int row0 = burstIdx * mLinesPerBurst;
    mCaches[burstIdx].applyDeramp(prf, kt, row0, burstIdx,
                                  mNearRange, mRangeSpacing, mFmRate);
}

void SentinelDataReader::derampBurstProfile(int burstIdx, const double a[4])
{
    if (burstIdx < 0 || burstIdx >= static_cast<int>(mCaches.size())) return;
    if (!mCaches[burstIdx].isLoaded()) return;
    mCaches[burstIdx].applyDerampProfile(a);
}

bool SentinelDataReader::readWindow(int x0, int y0, int w, int h, std::complex<float>* dst)
{
    if (!dst || w <= 0 || h <= 0) return false;
    if (x0 < 0 || y0 < 0 || x0 + w > mWidth || y0 + h > mHeight) return false;

    // TOPSAR 路径: 使用已加载的 burst cache (SoA 数据已缓存)
    if (mBurstCount > 0 && mLinesPerBurst > 0) {
        std::fill(dst, dst + static_cast<size_t>(w) * h, std::complex<float>(0.0f, 0.0f));

        int burstFirst = y0 / mLinesPerBurst;
        int burstLast  = (y0 + h - 1) / mLinesPerBurst;
        if (burstFirst < 0) burstFirst = 0;
        if (burstLast >= mBurstCount) burstLast = mBurstCount - 1;

        for (int bi = burstFirst; bi <= burstLast; ++bi) {
            if (!mCaches[bi].isLoaded()) continue;
            int burstRow0 = bi * mLinesPerBurst;
            int burstH    = (bi == mBurstCount - 1) ? mHeight - burstRow0 : mLinesPerBurst;

            int interY0 = std::max(y0, burstRow0);
            int interY1 = std::min(y0 + h, burstRow0 + burstH);
            if (interY0 >= interY1) continue;

            mCaches[bi].getWindow(x0, interY0 - burstRow0, w, interY1 - interY0,
                                  dst + (interY0 - y0) * w);
        }
        return true;
    }

    // 非TOPSAR 回退: 直接通过 GDAL 读取 (如 IfgGenerator dummyBand 路径)
    if (!mVsiDataset) return false;
    CPLErr err = GDALRasterIO(
        GDALGetRasterBand(static_cast<GDALDatasetH>(mVsiDataset), 1),
        GF_Read, x0, y0, w, h,
        dst, w, h, GDT_CFloat32, 0, 0);
    return err == CE_None;
}
