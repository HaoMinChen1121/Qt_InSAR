#include "algorithms/Coherence/WindowCoherence.h"
#include "services/Interferometry/steps/CoherenceEstimator.h"
#include "algorithms/Interferometry/PipelineContext.h"
#include "io/GeoTIFF/GdalSlcReader.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QFileInfo>

#include <algorithm>
#include <complex>
#include <vector>

// Step 5: 相干性估计 (5×5 多视网格滑窗)
//   γ = |Σ_w ifg| / Σ_w |ifg|  (含零填充像素的窗 → coh=0)
//   默认在滤波后产品上估计, 覆盖 merge/S1_POL_coh.tif — 与 ASF corr.tif 同口径;
//   outputPathOverride 非空时写指定路径 (raw coh 诊断口径, 滤波前产品)
bool CoherenceEstimator::execute(IfgPipelineContext& ctx)
{
    const QString inPath = ctx.filteredIfgPath.isEmpty()
        ? ctx.diffOutputBase + "_diff.tif"
        : ctx.filteredIfgPath;
    if (!QFileInfo::exists(inPath)) {
        ctx.errorMessage = QStringLiteral("CoherenceEstimator: input missing %1").arg(inPath);
        return false;
    }

    GdalSlcReader reader;
    if (!reader.open(inPath)) {
        ctx.errorMessage = QStringLiteral("CoherenceEstimator: cannot open %1").arg(inPath);
        return false;
    }
    const int w = reader.width(), h = reader.height();

    const QString cohPath = outputPathOverride.isEmpty()
        ? ctx.mergeOutputBase + "_coh.tif" : outputPathOverride;
    GDALDriverH drv = GDALGetDriverByName("GTiff");
    double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    GDALDatasetH hCoh = GDALCreate(drv, cohPath.toUtf8().constData(), w, h, 1,
                                   GDT_Float32, nullptr);
    if (!hCoh) {
        ctx.errorMessage = "CoherenceEstimator: cannot create output";
        reader.close();
        return false;
    }
    GDALSetGeoTransform(hCoh, gt);

    // 滑窗和用 cumsum 角点差分 (O(1)/像素)
    const int win = 5;
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<double> cRe(n), cIm(n), cMag(n), cVal(n);
    const int tileRows = 256;
    size_t idx = 0;
    for (int r0 = 0; r0 < h; r0 += tileRows) {
        if (mCancelled || ctx.cancelled) { GDALClose(hCoh); reader.close(); return false; }
        const int nRows = std::min(tileRows, h - r0);
        auto rows = reader.readBandWindow(0, 0, r0, w, nRows);
        for (int i = 0; i < nRows; ++i) {
            for (int c = 0; c < w; ++c, ++idx) {
                const auto v = rows.size() > i * w + c ? rows[i * w + c]
                                                       : std::complex<float>(0, 0);
                cRe[idx] = v.real();
                cIm[idx] = v.imag();
                cMag[idx] = std::sqrt(static_cast<double>(v.real()) * v.real()
                                      + static_cast<double>(v.imag()) * v.imag());
                cVal[idx] = cMag[idx] > 1e-6 ? 1.0 : 0.0;
            }
        }
    }
    reader.close();

    coherence::prefixSums(w, h, cRe, cIm, cMag, cVal);
    QVector<float> rowCoh(w);
    for (int r = 0; r < h; ++r) {
        if (mCancelled || ctx.cancelled) { GDALClose(hCoh); return false; }
        coherence::computeRow(w, h, cRe, cIm, cMag, cVal, r, win, rowCoh);
        GDALRasterIO(GDALGetRasterBand(hCoh, 1), GF_Write, 0, r, w, 1,
                     rowCoh.data(), w, 1, GDT_Float32, 0, 0);
    }
    GDALClose(hCoh);

    if (outputPathOverride.isEmpty()) {
        ctx.outputBand.cohFile = QStringLiteral("merge/S1_%1_coh.tif")
            .arg(ctx.outputBand.polarization);
    }
    qDebug() << "[CoherenceEst] SUCCESS (5x5) ->" << cohPath;
    return true;
}
