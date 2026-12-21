#include "SincResampler.h"
#include "../PipelineContext.h"
#include "algorithms/SincInterpolator.h"
#include "algorithms/SincInterpCore.h"
#include "algorithms/ComplexSoA.h"
#include "algorithms/DerampCore.h"
#include "TopsMath.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include "dataaccess/impl/GdalSlcWriter.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QTextStream>
#include <QApplication>
#include <QThread>
#include <QtConcurrent>
#include <QFuture>
#include <gdal_priv.h>
#include <cmath>
#include <algorithm>
#include <algorithm>
#include <cmath>

static QMutex gSincProfileMutex;
static void sincProfileLog(const QString& msg) {
    qDebug() << msg;
    QMutexLocker lock(&gSincProfileMutex);
    QString path = QCoreApplication::applicationDirPath() + "/profile_sinc.txt";
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
        QTextStream ts(&f); ts << msg << "\n";
    }
}

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

bool SincResampler::resampleNonTopsar(PipelineContext& ctx) {
    const auto& p = *ctx.params;
    int mW = ctx.data.masterWidth, mH = ctx.data.masterHeight;
    int sW = ctx.data.slaveWidth, sH = ctx.data.slaveHeight;
    bool useSinc = (p.resamplingMethod == "Sinc");
    int sincW = p.sincWindowSize; double beta = p.sincBeta;
    int readR = useSinc ? sincW : 2;

    GdalSlcWriter writer;
    if (!writer.create(ctx.outputPath, mW, mH, 1)) {
        ctx.errorMessage = QStringLiteral("SincResampler: create output fail"); return false;
    }
    if (ctx.masterReader)
        writer.copyGeoreferencing(ctx.masterReader->datasetHandle(), QString());
    qDebug() << QStringLiteral("[Step9] non-TOPSAR resample %1x%2 method=%3").arg(mW).arg(mH).arg(p.resamplingMethod);

    QVector<std::complex<float>> rowBuf(mW);
    int step = std::max(1, mH / 100);
    for (int row = 0; row < mH; ++row) {
        if (mCancelled) return false;
        double aLoc = static_cast<double>(row) / mH;

        // 逐列方位偏移 (range-dependent azimuth): 条带覆盖 min/max
        double minRo = 1e9, maxRo = -1e9;
        QVector<double> rowOffs(mW);
        for (int c = 0; c < mW; ++c) {
            double rN = static_cast<double>(c) / mW;
            rowOffs[c] = ctx.aziPoly.coeffs[0] + ctx.aziPoly.coeffs[1] * aLoc
                       + ctx.aziPoly.coeffs[2] * rN;
            minRo = qMin(minRo, rowOffs[c]);
            maxRo = qMax(maxRo, rowOffs[c]);
        }
        int minRoI = (int)std::floor(minRo), maxRoI = (int)std::ceil(maxRo);

        int sY0 = row + minRoI - readR;
        int sYH = (maxRoI - minRoI) + readR * 2 + 1;
        if (sY0 < 0) { sYH += sY0; sY0 = 0; }
        if (sY0 + sYH > sH) sYH = sH - sY0;
        if (sYH <= 0) { rowBuf.fill({0, 0}); }
        else {
            auto sWin = ctx.slaveReader->readBandWindow(0, 0, sY0, sW, sYH);
            for (int c = 0; c < mW; ++c) {
                double rN = static_cast<double>(c) / mW;
                double colOff = ctx.rangePoly.coeffs[0] + ctx.rangePoly.coeffs[1]*rN
                    + ctx.rangePoly.coeffs[2]*aLoc + ctx.rangePoly.coeffs[3]*rN*aLoc
                    + ctx.rangePoly.coeffs[4]*rN*rN + ctx.rangePoly.coeffs[5]*aLoc*aLoc;
                double sx = c + colOff;
                double sy = (row + rowOffs[c]) - sY0;   // 条带内位置
                if (sx >= 0 && sx < sW - 1)
                    rowBuf[c] = useSinc ? sincInterp2D(sWin, sW, sYH, sx, sy, sincW, beta)
                                        : bilinearInterp2D(sWin, sW, sYH, sx, sy);
                else
                    rowBuf[c] = {0, 0};
            }
        }
        writer.writeRow(row, rowBuf);
        if (row % step == 0) QApplication::processEvents();
    }
    return true;
}

// ── 从内存条带内插单个像素 ──
static std::complex<float> interpFromStrip(const QVector<std::complex<float>>& strip,
    int sW, int sH, double sx, double sy,
    bool useSinc, int sincW, double beta)
{
    if (sx < 0 || sx >= sW - 1) return {0, 0};
    return useSinc ? sincInterp2D(strip, sW, sH, sx, sy, sincW, beta)
                   : bilinearInterp2D(strip, sW, sH, sx, sy);
}

// ── 从SoA burst缓冲区零拷贝提取条带视图 ──
static sar::ComplexSoAView extractSoaView(
    const sar::ComplexSoAView& soaBurst,
    int sW, int burstH, int burstRow0, int sY0, int sYH)
{
    if (sYH <= 0) return {};
    int localY0 = qMax(sY0, burstRow0) - burstRow0;
    int localY1 = qMin(sY0 + sYH, burstRow0 + burstH) - burstRow0;
    int h = localY1 - localY0;
    if (h <= 0) return {};
    int offset = localY0 * sW;
    return {soaBurst.re + offset, soaBurst.im + offset, sW * h};
}

// ── 计算一行的 slave 坐标 (方位偏移逐列: range-dependent azimuth) ──
struct RowCoords {
    QVector<double> sx;
    QVector<double> sy;   // 每列方位插值位置 (条带内坐标)
    int sY0, sYH;
};

static RowCoords computeRowCoords(int gRow, int masterRow, int mW, int mH, int sH,
    const RangePolynomial& rP, const AzimuthPolynomial& aP, int readR,
    const std::vector<float>* dem, int demW, int demH,
    double demNear, double demFar, double demSpacing,
    double demBperp, int demSign)
{
    RowCoords rc;
    rc.sx.resize(mW);
    rc.sy.resize(mW);
    double aLoc = (double)masterRow / mH;

    double minRo = 1e9, maxRo = -1e9;
    QVector<double> rowOffs(mW);
    for (int c = 0; c < mW; ++c) {
        double rN = (double)c / mW;
        rowOffs[c] = aP.coeffs[0] + aP.coeffs[1]*aLoc + aP.coeffs[2]*rN;
        minRo = qMin(minRo, rowOffs[c]);
        maxRo = qMax(maxRo, rowOffs[c]);
    }
    int minRoI = (int)std::floor(minRo), maxRoI = (int)std::ceil(maxRo);

    rc.sY0 = gRow + minRoI - readR;
    rc.sYH = (maxRoI - minRoI) + readR * 2 + 1;
    if (rc.sY0 < 0) { rc.sYH += rc.sY0; rc.sY0 = 0; }
    if (rc.sY0 + rc.sYH > sH) rc.sYH = sH - rc.sY0;

    // 地形校正距离偏移已禁用 (2026-08-16 第十八轮定案):
    // 旧公式 Δr = sign·h·|B⊥|/(R·sin²θ)/ρr 对同轨道重复对是三重错误:
    // ① 相关器实测偏移已包含地形 (双计) ② 同高度轨道对的零多普勒距离偏移
    // 几乎与高度无关 (数值验证: h 0→4800m 变化仅 0.04px — 基线近水平,
    // 入射角差≈0) ③ sin²θ 分母使量级 ~5 倍偏大。保留 DEM 管路供后续
    // 升/降轨交叉对时按正确模型重做。
    Q_UNUSED(dem); Q_UNUSED(demW); Q_UNUSED(demH);
    Q_UNUSED(demNear); Q_UNUSED(demFar); Q_UNUSED(demSpacing);
    Q_UNUSED(demBperp); Q_UNUSED(demSign);

    for (int c = 0; c < mW; ++c) {
        double rN = (double)c / mW;
        double colOff = rP.coeffs[0] + rP.coeffs[1]*rN + rP.coeffs[2]*aLoc
                      + rP.coeffs[3]*rN*aLoc + rP.coeffs[4]*rN*rN + rP.coeffs[5]*aLoc*aLoc;
        // 与 resampleNonTopsar 及粗配准测量构造一致:
        // master(c) ≈ slave(c + rangeOff) → sx = c + colOff
        rc.sx[c] = c + colOff;
        rc.sy[c] = (gRow + rowOffs[c]) - rc.sY0;
    }
    return rc;
}

// ── 并行重采样批次 ──
struct ResampleWorkItem {
    int gRowSrc, gRowOut;
    RangePolynomial rangePoly;
    AzimuthPolynomial aziPoly;
};

struct CoverageRow {
    int target=0,mapped=0,eligible=0,nonzero=0,nonfinite=0;
};
struct ResampleConfig {
    CoverageRow* counts=nullptr; // disjoint local rows across workers
    const tops::Mask* raw=nullptr;
    tops::BurstCarrier carrier;
    sar::ComplexSoAView fullBurstSoA;  // SoA burst缓冲区(已deramp)
    int sW, burstH, burstRow0, sH, mW, mH;
    const tops::Mask *sourceMask=nullptr,*targetMask=nullptr;
    int sincW; double beta;
    QVector<QVector<float>>* sincLUT;
    // 地形校正 (共享 DEM 只读)
    const std::vector<float>* dem = nullptr;
    int demW = 0, demH = 0;
    double demNear = 0, demFar = 0, demSpacing = 0;
    double demBperp = 0;
    int demSign = 1;
};

static QVector<QPair<int, QVector<std::complex<float>>>> processResampleBatch(
    QVector<ResampleWorkItem> batch, ResampleConfig cfg)
{
    QVector<QPair<int, QVector<std::complex<float>>>> results;
    sar::ComplexSoA tempSoA;
    QVector<double> syBuf;

    for (const auto& w : batch) {
        const int line=w.gRowSrc-cfg.burstRow0;
        auto& stats=cfg.counts[line];
        stats.target=cfg.mW;
        if(cfg.targetMask && !cfg.targetMask->empty()) {
            const auto bounds=cfg.targetMask->at(line);
            stats.target=qMax(0,bounds.hi-bounds.lo+1);
        }
        auto rc = computeRowCoords(w.gRowSrc, w.gRowOut, cfg.mW, cfg.mH, cfg.sH,
            w.rangePoly, w.aziPoly, cfg.sincW,
            cfg.dem, cfg.demW, cfg.demH,
            cfg.demNear, cfg.demFar, cfg.demSpacing,
            cfg.demBperp, cfg.demSign);  // readR = sincW

        QVector<std::complex<float>> rowBuf(cfg.mW);
        if (rc.sYH <= 0) {
            rowBuf.fill({0, 0});
            results.append({w.gRowOut, std::move(rowBuf)});
            continue;
        }

        // 零拷贝SoA视图
        auto stripView = extractSoaView(cfg.fullBurstSoA, cfg.sW,
            cfg.burstH, cfg.burstRow0, rc.sY0, rc.sYH);
        int actualStripH = stripView.size / cfg.sW;
        if (actualStripH <= 0) {
            rowBuf.fill({0, 0});
            results.append({w.gRowOut, std::move(rowBuf)});
            continue;
        }

        // 条带被裁剪时校正 sy 原点 (实际条带起点可能晚于请求起点)
        const int actualStripY0 = std::max(rc.sY0, cfg.burstRow0);
        const double syShift = actualStripY0 - rc.sY0;

        // SoA直传: Horizontal SoA → tempSoA (SoA) → Vertical SoA → rowBuf (AoS)
        sar::sincInterp1D_Horizontal_SoA(stripView, cfg.sW, actualStripH, rc.sx,
            *cfg.sincLUT, cfg.sincW, tempSoA, cfg.mW);
        syBuf.resize(cfg.mW);
        for (int c = 0; c < cfg.mW; ++c)
            syBuf[c] = rc.sy[c] - syShift;   // 条带内位置 (裁剪原点校正)
        sar::sincInterp1D_Vertical_SoA(
            tempSoA.view(0, actualStripH * cfg.mW),
            actualStripH, cfg.mW, syBuf, *cfg.sincLUT, cfg.sincW, rowBuf.data());

        for (int c = 0; c < cfg.mW; ++c) {
            const double localY=actualStripY0-cfg.burstRow0+syBuf[c];
            const int y=int(std::floor(localY)),x=int(std::floor(rc.sx[c]));
            if (!tops::valid(cfg.targetMask,line,c) || syBuf[c]<0 || syBuf[c]>actualStripH-1 ||
                rc.sx[c]<0 || rc.sx[c]>cfg.sW-1 || !tops::valid(cfg.raw,y,x)) {
                rowBuf[c]={0,0}; continue;
            }
            ++stats.mapped;
            if(!tops::valid(cfg.sourceMask,y,x)) { rowBuf[c]={0,0}; continue; }
            ++stats.eligible;
            rowBuf[c]=cfg.carrier.restore(rowBuf[c],rc.sx[c],localY);
            if(!std::isfinite(rowBuf[c].real()) || !std::isfinite(rowBuf[c].imag()))
                ++stats.nonfinite;
            else if(rowBuf[c]!=std::complex<float>{}) ++stats.nonzero;
        }
        results.append({w.gRowOut, std::move(rowBuf)});
    }
    return results;
}

bool SincResampler::resampleTopsar(PipelineContext& ctx) {
    ctx.rowProbes.clear();
    const auto& p = *ctx.params;
    int mW = ctx.data.masterWidth, mH = ctx.data.masterHeight;
    int sW = ctx.data.slaveWidth, sH = ctx.data.slaveHeight;
    int N = ctx.data.burstCount, L = ctx.data.linesPerBurst;
    if (p.resamplingMethod != "Sinc")
        qWarning() << "[TOPS] using complex sinc interpolation for TOPS";
    const int sincW = qMax(1,p.sincWindowSize);
    const double beta = p.sincBeta;

    double prf    = (ctx.data.masterAzimuthFrequency > 0)
                         ? ctx.data.masterAzimuthFrequency : p.masterPrf;
    double kt     = ctx.data.slaveAzimuthFmRate;
    bool doDeramp = !ctx.xmlPhase.empty() || ((std::abs(kt) > 1e-6) && (prf > 0));

    QVector<QVector<float>> sincLUT;
    initSincLUT(sincW, beta, sincLUT);

    qDebug() << QStringLiteral("[Step9] band=%1 usingPrf=%2 Hz")
        .arg(ctx.masterBand->subSwath).arg(prf, 0, 'f', 2);

    if (ctx.burstResults.size() < N) {
        ctx.errorMessage = "SincResampler: burstResults not populated"; return false;
    }

    qDebug() << QStringLiteral("[Step9] TOPSAR resample %1x%2 %3bursts (no deburst) deramp=%4")
        .arg(mW).arg(mH).arg(N).arg(doDeramp ? "on" : "off");

    GdalSlcWriter writer;
    if (!writer.create(ctx.outputPath, mW, mH, 1)) {
        ctx.errorMessage = QStringLiteral("SincResampler: create output fail"); return false;
    }
    {
        void* geoRefHandle = ctx.useBurstCache
            ? (ctx.masterSdr ? ctx.masterSdr->datasetHandle() : nullptr)
            : (ctx.masterReader ? ctx.masterReader->datasetHandle() : nullptr);
        if (geoRefHandle)
            writer.copyGeoreferencing(geoRefHandle, QString());
    }

    int step = std::max(1, mH / 100);
    int nThreads = qBound(1, QThread::idealThreadCount(), 12);

    QElapsedTimer totalTimer; totalTimer.start();
    QJsonArray outputAudit;
    std::vector<CoverageRow> previous;
    qint64 totalReadUs = 0, totalDerampUs = 0, totalSincUs = 0, totalWriteUs = 0;

    for (int b = 0; b < N; ++b) {
        if (mCancelled) return false;
        qDebug() << QStringLiteral("[Step9] burst %1/%2 reading full burst...").arg(b+1).arg(N);

        auto& br = ctx.burstResults[b];
        br.usedRate=ctx.useBurstCache ? ctx.derampRate : 0;
        int burstRow0 = b * L;

        // ── 辅影像 burst: 按 burstPairs 匹配结果取对应索引/起始行 ──
        int slaveBurstIdx = b;
        int sN = ctx.slaveBand->burstCount > 0 ? ctx.slaveBand->burstCount : N;
        if (ctx.burstPairs.size() == N
            && ctx.burstPairs[b].isValid
            && ctx.burstPairs[b].slaveBurstIdx >= 0
            && ctx.burstPairs[b].slaveBurstIdx < sN)
            slaveBurstIdx = ctx.burstPairs[b].slaveBurstIdx;
        int sL = ctx.slaveBand->linesPerBurst > 0 ? ctx.slaveBand->linesPerBurst : L;
        const int slaveRow0 = ctx.slaveRowFor(burstRow0);
        // Adjacent bursts overlap in time. Never treat their TIFF rows as
        // consecutive samples of the same chirp.
        if (slaveRow0 < 0 || sL <= 0 || slaveRow0 + sL > sH) {
            ctx.errorMessage = QStringLiteral("Invalid slave burst extent: index=%1 start=%2 lines=%3 height=%4")
                .arg(slaveBurstIdx).arg(slaveRow0).arg(sL).arg(sH);
            return false;
        }
        // ── 获取 burst SoA 数据 ──
        qint64 readUs = 0, derampUs = 0;
        sar::ComplexSoA soaBurst;          // 拥有内存 (非缓存路径)
        sar::ComplexSoAView burstView;     // 最终使用的视图
        int winRow0 = slaveRow0;           // 窗口原点 (缓存路径 = burst 起始行)

        if (ctx.useBurstCache && ctx.slaveSdr) {
            // ── 缓存路径: 零拷贝, 数据已 deinterleaved + deramped ──
            burstView = ctx.slaveSdr->burstSoaView(slaveBurstIdx);
            if (!burstView.re || !burstView.im) {
                ctx.errorMessage = QStringLiteral("SincResampler: null cached burst view");
                return false;
            }
            if (burstView.size / sW <= 0 || burstView.size / sW > sL) {
                ctx.errorMessage = QStringLiteral("SincResampler: invalid cached burst view");
                return false;
            }
        } else {
            const int readH = sL;
            if (readH <= 0 || !ctx.slaveReader) {
                ctx.errorMessage = QStringLiteral("SincResampler: no slave reader for expanded window");
                return false;
            }
            QElapsedTimer rt; rt.start();
            QVector<std::complex<float>> fullBurst =
                ctx.slaveReader->readBandWindow(0, 0, winRow0, sW, readH);
            readUs = rt.nsecsElapsed() / 1000;
            if (fullBurst.size() != readH * sW) {
                ctx.errorMessage = QStringLiteral("SincResampler: readBandWindow empty");
                return false;
            }
            const int winH = fullBurst.size() / sW;
            rt.start();
            soaBurst.fromAos(fullBurst.constData(), fullBurst.size());
            if (!ctx.xmlPhase.empty()) {
                tops::BurstCarrier model{sW,sL};
                ctx.attachPhase(model,slaveBurstIdx);
                ctx.roundTrip.append(tops::rotateChecked(soaBurst.view(0,sW*sL),model,slaveBurstIdx));
            } else if (doDeramp) {
                // 数据驱动实测 chirp (annotation 值与数据真实值可差 ~750 Hz/s —
                // 用错值 deramp 后插值核内相位旋转 → 输出相位=噪声不可修复)
                double conc = 0;
                // centerRow 为窗口相对坐标 (r ∈ [0, winH))
                const double ktMeas = sar::measureAzimuthFmRateSoa(
                    soaBurst.re, soaBurst.im, sW, winH, prf,
                    winH / 2.0, &conc);
                const double ktUse = (conc > 0.2 && conc < 1.5) ? ktMeas : kt;
                if (conc > 0.2 && conc < 1.5)
                    qDebug() << "[Step9] burst" << (b + 1)
                             << "measured kt=" << ktMeas << "(conc=" << conc << ")";
                br.usedRate=ktUse;
                sar::applyDeramp_SoA(soaBurst, sW, winH, winRow0, slaveBurstIdx, prf, ktUse,
                                     ctx.slaveBand ? ctx.slaveBand->nearRange : 0.0,
                                     ctx.slaveBand ? ctx.slaveBand->rangeSpacing : 0.0,
                                     kt);
            }
            derampUs = rt.nsecsElapsed() / 1000;
            fullBurst.clear();
            burstView = soaBurst.view(0, sW * winH);
            qDebug().nospace() << "[Step9] burst " << (b + 1)
                << " expanded window (GDAL) winRow0=" << winRow0
                << " winH=" << winH;
        }

        // ── 构建工作项 + 分批 (输出行 = 主 burst 全部 L 行, 与窗口高度解耦) ──
        QVector<ResampleWorkItem> items;
        items.reserve(L);
        for (int r = 0; r < L; ++r)
            items.append({slaveRow0 + r, burstRow0 + r,
                          br.rangePoly, br.aziPoly});

        int batchSz = qMax(1, (items.size() + nThreads * 4 - 1) / (nThreads * 4));
        QList<QVector<ResampleWorkItem>> batches;
        for (int i = 0; i < items.size(); i += batchSz) {
            QVector<ResampleWorkItem> batch;
            for (int j = i; j < qMin(i + batchSz, items.size()); ++j)
                batch.append(items[j]);
            batches.append(batch);
        }

        // ── SoA直传: 所有线程共享 burst 只读视图 ──
        ResampleConfig rcfg;
        std::vector<CoverageRow> counts(L);
        rcfg.counts=counts.data();
        tops::Mask raw;
        if(slaveBurstIdx<ctx.slaveTiming.size() && ctx.mask(b,true) && !ctx.mask(b,true)->empty() )
            raw=tops::validRows(ctx.slaveTiming[slaveBurstIdx],sL,sW,0);
        rcfg.raw=&raw;
        rcfg.targetMask=ctx.mask(b,false);
        rcfg.sourceMask=ctx.mask(b,true);
        rcfg.carrier = {sW, sL, prf, br.usedRate, ctx.slaveBand->nearRange,
                        ctx.slaveBand->rangeSpacing, ctx.useBurstCache ? ctx.slaveBand->azimuthFmRate : kt};
        ctx.attachPhase(rcfg.carrier,slaveBurstIdx);
        if (b == 0) qDebug() << "[Step9] slave carrier restored before write:" << (rcfg.carrier.columns || br.usedRate != 0);
        rcfg.fullBurstSoA = burstView;
        rcfg.sW = sW; rcfg.burstH = burstView.size / sW; rcfg.burstRow0 = winRow0;
        rcfg.sH = sH;
        rcfg.mW = mW; rcfg.mH = mH;
        rcfg.sincW = sincW; rcfg.beta = beta;
        rcfg.sincLUT = &sincLUT;
        // 地形校正配准 (ctx 共享 DEM)
        rcfg.dem = ctx.demData;
        rcfg.demW = ctx.demW; rcfg.demH = ctx.demH;
        rcfg.demNear = ctx.demNearRange; rcfg.demFar = ctx.demFarRange;
        rcfg.demSpacing = ctx.demRangeSpacing;
        rcfg.demBperp = ctx.demBperp;
        rcfg.demSign = ctx.demSign;

        // ── Sinc插值并行 (纯SoA, 零拷贝) ──
        QElapsedTimer st; st.start();
        QList<QFuture<QVector<QPair<int, QVector<std::complex<float>>>>>> futures;
        for (int i = 0; i < batches.size(); ++i)
            futures.append(QtConcurrent::run(processResampleBatch, batches[i], rcfg));

        QVector<QPair<int, QVector<std::complex<float>>>> allRows;
        for (auto& f : futures)
            allRows += f.result();
        std::sort(allRows.begin(), allRows.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
        qint64 sincUs = st.nsecsElapsed() / 1000;

        qint64 target=0,mapped=0,eligible=0,nonzero=0;
        int first=-1,last=-1,validLines=0,empty=0;
        for(int y=0;y<L;++y) {
            const auto& r=counts[y];
            if(r.nonfinite) {
                ctx.errorMessage=QStringLiteral("Non-finite TOPS output at burst %1 line %2").arg(b+1).arg(y);
                return false;
            }
            target+=r.target; mapped+=r.mapped; eligible+=r.eligible; nonzero+=r.nonzero;
            if(r.nonzero) { if(first<0) first=y; last=y; ++validLines; }
            else if(r.eligible) ++empty;
        }
        QJsonObject audit{{"burst",b+1},{"targetValidPixels",double(target)},
            {"mappedSourceValidPixels",double(mapped)},{"kernelRejectedPixels",double(mapped-eligible)},
            {"outputValidPixels",double(eligible)},{"nonzeroPixels",double(nonzero)},
            {"zeroInsideValidPixels",double(eligible-nonzero)},{"emptyEligibleRows",empty},
            {"firstNonzeroRow",first},{"lastNonzeroRow",last},{"nonzeroRows",validLines}};
        if(b>0 && int(previous.size())==L) {
            const double hz=ctx.data.masterAzimuthFrequency>0 ? ctx.data.masterAzimuthFrequency : ctx.params->masterPrf;
            const int overlap=tops::overlap(L,ctx.masterCycle(b,0),hz);
            if(overlap>0 && overlap<L) {
                int before=0,after=0;
                for(int y=0;y<overlap;++y) {
                    const auto& a=previous[L-overlap+y];const auto& d=counts[y];
                    before+=a.target>0 && d.target>0;
                    after+=a.nonzero>0 && d.nonzero>0;
                }
                audit["overlapValidRowsBefore"]=before;
                audit["overlapValidRowsAfter"]=after;
            }
        }
        previous=std::move(counts);
        outputAudit.append(audit);
        qDebug()<<"[OutputCoverage]"<<audit;
        // ── 诊断: 重采样保真度自检 (INSAR_IDENTITY_RESAMPLE=1, 仅 burst 0) ──
        // 比较 sinc 输出 vs deramped 窗口内最近整数位置的原始值:
        //   相干性 ~0.8+ → 重采样器保真 (亚像元取整误差上限 sinc(0.5)²≈0.41);
        //   相干性 ~0.2-0.3 → 重采样/deramp 链损坏相位 (2026-08-16 白噪声根因定位)
        if (b == 0 && qEnvironmentVariableIntValue("INSAR_IDENTITY_RESAMPLE") == 1) {
            double sRe = 0, sIm = 0, mA = 0, mB = 0;
            long cnt = 0;
            const int stepC = 16;
            const int winH = burstView.size / sW;
            for (const auto& row : allRows) {
                const int outRow = row.first;
                const int k = outRow - burstRow0;
                const double an = static_cast<double>(outRow) / mH;
                for (int c = 0; c < mW; c += stepC) {
                    const double rn = static_cast<double>(c) / mW;
                    const auto& rP = br.rangePoly.coeffs;
                    const auto& aP = br.aziPoly.coeffs;
                    const double rOff = rP[0] + rP[1]*rn + rP[2]*an
                        + rP[3]*rn*an + rP[4]*rn*rn + rP[5]*an*an;
                    const double aOff = aP[0] + aP[1]*an + aP[2]*rn;
                    const int srcRow = static_cast<int>(std::lround(
                        slaveRow0 + k + aOff - winRow0));
                    const int srcCol = c + static_cast<int>(std::lround(rOff));
                    if (srcRow < 0 || srcCol < 0 || srcRow >= winH || srcCol >= sW) continue;
                    const long idx = static_cast<long>(srcRow) * sW + srcCol;
                    const std::complex<float> ref(burstView.re[idx], burstView.im[idx]);
                    const auto out = row.second[c] * std::complex<float>(std::polar(1.0,
                        rcfg.carrier.phase(c+rOff,k+aOff)));
                    sRe += static_cast<double>(out.real())*ref.real() + static_cast<double>(out.imag())*ref.imag();
                    sIm += static_cast<double>(out.imag())*ref.real() - static_cast<double>(out.real())*ref.imag();
                    mA += static_cast<double>(out.real())*out.real() + static_cast<double>(out.imag())*out.imag();
                    mB += static_cast<double>(ref.real())*ref.real() + static_cast<double>(ref.imag())*ref.imag();
                    ++cnt;
                }
            }
            const double coh = cnt > 0
                ? std::sqrt(sRe*sRe + sIm*sIm) / std::sqrt(std::max(1e-30, mA * mB)) : 0.0;
            qWarning().nospace() << "[Step9 DIAG] identity-check coh="
                << QString::number(coh, 'f', 4) << " samples=" << cnt
                << " (sinc output vs deramped nearest-integer window; >=0.8=resampler OK)";
        }

        // ── 写出 ──
        st.start();
        for (const auto& row : allRows) {
            const int local=row.first-burstRow0;
            if (local==L/16 || local==L/2 || local==L-1-L/16) {
                const int x=mW/2-qMin(64,mW/2);
                ctx.rowProbes.append(PipelineContext::RowProbe{x,row.first,row.second.mid(x,qMin(128,mW))});
            }
            if (!writer.writeRow(row.first, row.second)) {
                ctx.errorMessage = QStringLiteral("Cannot write output row %1 to %2")
                    .arg(row.first).arg(ctx.outputPath);
                return false;
            }
            if (row.first % step == 0) QApplication::processEvents();
        }
        qint64 writeUs = st.nsecsElapsed() / 1000;
        QApplication::processEvents();

        totalReadUs += readUs; totalDerampUs += derampUs;
        totalSincUs += sincUs; totalWriteUs += writeUs;
        sincProfileLog(QStringLiteral("[Step9 PROFILE] burst %1 | read:%2ms deramp:%3ms sinc:%4ms write:%5ms")
            .arg(b+1).arg(readUs/1000).arg(derampUs/1000).arg(sincUs/1000).arg(writeUs/1000));
    }

    if (!writer.flush()) { ctx.errorMessage = writer.lastError(); return false; }
    ctx.qualityReport.esdLoop["outputCoverage"]=outputAudit;
    qint64 totalMs = totalTimer.nsecsElapsed() / 1000000;
    sincProfileLog(QStringLiteral("[Step9 TIMING] %1 bursts | read:%2ms deramp:%3ms sinc:%4ms write:%5ms total:%6ms")
        .arg(N).arg(totalReadUs/1000).arg(totalDerampUs/1000).arg(totalSincUs/1000).arg(totalWriteUs/1000).arg(totalMs));
    return true;
}

bool SincResampler::execute(PipelineContext& ctx) {
    if (ctx.isTopsar) return resampleTopsar(ctx);
    else return resampleNonTopsar(ctx);
}
