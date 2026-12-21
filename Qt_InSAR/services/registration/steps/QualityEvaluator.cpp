#include "QualityEvaluator.h"
#include "TopsMath.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include "../PipelineContext.h"
#include "algorithms/Correlation.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include <QDebug>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
// Sample local complex coherence before any amplitude acceptance test.
// Restore the slave carrier only in this diagnostic, using the actual rate
// used for interpolation. No flat-earth or topographic phase removal here.
void sampleCoherence(const PipelineContext& ctx, int b, int x, int y, int n,
                     const QVector<std::complex<float>>& m,
                     const QVector<std::complex<float>>& s,
                     std::vector<tops::Observation>& blocks) {
    const auto& br=ctx.burstResults[b];
    const auto& band=*ctx.slaveBand;
    const auto& d=ctx.data;
    const double hz=d.masterAzimuthFrequency>0 ? d.masterAzimuthFrequency : ctx.params->masterPrf;
    if (!(hz>0) || !std::isfinite(br.usedRate) || std::abs(br.usedRate)<1e-6) return;
    const auto& p=br.rangePoly.coeffs;
    const auto& q=br.aziPoly.coeffs;
    for (int r=0;r+8<=n;r+=8) for (int c=0;c+8<=n;c+=8) {
        double mm=0,ss=0;
        std::complex<double> sum{};
        int good=0;
        for (int j=r;j<r+8;++j) for (int i=c;i<c+8;++i) {
            const int k=j*n+i;
            if (!std::norm(m[k]) || !std::norm(s[k])) continue;
            const double a=double(y+j)/d.masterHeight,t=double(x+i)/d.masterWidth;
            const double sx=x+i+p[0]+p[1]*t+p[2]*a+p[3]*t*a+p[4]*t*t+p[5]*a*a;
            if (!(sx>=0 && sx<d.slaveWidth)) continue;
            const double sy=y+j-b*d.linesPerBurst+q[0]+q[1]*a+q[2]*t;
            const int start=int(sx)/16*16;
            const double center=start+qMin(16,d.slaveWidth-start)*0.5;
            const double rate=tops::rate(center,d.slaveWidth,band.nearRange,band.rangeSpacing,
                                         br.usedRate,band.azimuthFmRate);
            const double time=(sy-0.5*d.linesPerBurst)/hz;
            const std::complex<double> ref=m[k], sec=s[k];
            sum+=ref*std::conj(sec)*std::polar(1.,3.141592653589793*rate*time*time);
            mm+=std::norm(ref); ss+=std::norm(sec); ++good;
        }
        if (good>=48 && mm>0 && ss>0) {
            const double rho=std::abs(sum)/std::sqrt(mm*ss);
            if (std::isfinite(rho)) blocks.push_back({std::min(1.,rho),1});
        }
    }
}


// ── 配准后互相关验证: 主影像 vs 注册辅影像 (振幅域) ──
// 3 个 512² 窗 (中 burst, 近/中/远距), FFT 幅度相关 ±4px 中心峰搜索
// (防场景周期旁瓣劫持 — 2026-08-15 喀什农田 ±10px 旁瓣教训) +
// 抛物线亚像素。峰值位置 = 残余失配 (亚像素), 峰值高度只记录不设门
// (12 天对振幅相关 ~0.1, 是场景/时间基线函数, 非配准指标)。
void postCoregCheck(PipelineContext& ctx, QualityReport& r)
{
    if (ctx.outputPath.isEmpty() || (!ctx.outputPath.startsWith("/vsimem/") && !QFileInfo::exists(ctx.outputPath)))
        return;
    const QString mPath = ctx.masterLocalPath.isEmpty()
        ? ctx.masterBand->rasterPath : ctx.masterLocalPath;
    GdalSlcReader mR, sR;
    const bool cache=ctx.isTopsar && ctx.useBurstCache && ctx.masterSdr;
    if ((!cache && !mR.open(mPath)) || !sR.open(ctx.outputPath)) {
        qWarning() << "[Step10] post-coreg check: cannot open"
                   << mPath << "/" << ctx.outputPath;
        return;
    }
    if (ctx.isTopsar) {
        // Held-out locations, distinct from the fitting grid. Compare the actual
        // resampled output against master amplitudes using signed ZNCC lags.
        const int L=ctx.data.linesPerBurst, W=ctx.data.masterWidth;
        const int n=qMin(192,qMin(L/2,W/6));
        if (n<32) return;
        std::vector<tops::Observation> along,across,blocks;
        double sum=0;
        for (int b=0;b<ctx.data.burstCount;++b) {
            const int y=b*L+int(0.42*L)-n/2;
            int verified=0;
            for (int i=1;i<=5;++i) {
                const int x=W*i/6-n/2;
                QVector<std::complex<float>> a(n*n);
                if (cache) {
                    if (!ctx.masterSdr->readWindow(x,y,n,n,a.data())) continue;
                } else a=mR.readBandWindow(0,x,y,n,n);
                auto z=sR.readBandWindow(0,x,y,n,n);
                if (a.size()!=n*n || z.size()!=n*n) continue;
                if (b<ctx.burstResults.size()) sampleCoherence(ctx,b,x,y,n,a,z,blocks);
                auto peak=tops::rangePeak(a.constData(),z.constData(),n,6,ctx.params->correlationThreshold);
                if (!(peak.weight>0)) continue;
                across.push_back({peak.shift,peak.weight});
                along.push_back({peak.azimuth,peak.weight});
                r.postCoregWindowRangeRes.append(peak.shift);
                r.postCoregWindowAziRes.append(peak.azimuth);
                r.postCoregWindowPeak.append(peak.weight);
                sum+=peak.weight;
                ++verified;
            }
            if (verified>=2) ++r.verifiedBursts;
            qDebug() << "[Step10] burst" << b+1 << "verified windows" << verified << "/5";
        }
        r.coherenceBlocks=int(blocks.size());
        if (!blocks.empty()) {
            r.localCoherenceMedian=tops::median(blocks);
            qDebug()<<"[Step10] local complex coherence 8x8 median"<<r.localCoherenceMedian
                    <<"blocks"<<r.coherenceBlocks<<"(unflattened)";
        } else qWarning()<<"[Step10] local complex coherence unavailable";
        r.postCoregWindows=int(along.size());
        if (!along.empty()) {
            r.postCoregResidualRange=tops::median(across);
            r.postCoregResidualAzimuth=tops::median(along);
            r.postCoregPeakValue=sum/along.size();
            qDebug() << "[Step10] post-coreg ZNCC windows" << r.postCoregWindows
                     << "median R/A" << r.postCoregResidualRange << r.postCoregResidualAzimuth;
        } else qWarning() << "[Step10] no valid post-coreg windows";
        return;
    }
    const int w = mR.width(), h = mR.height();
    const int N = ctx.data.burstCount, L = std::max(1, ctx.data.linesPerBurst);
    const int bMid = N / 2;
    const int rowC = (ctx.data.burstStartLines.size() > bMid
                      ? ctx.data.burstStartLines[bMid] : bMid * L) + L / 2;
    constexpr int win = 512, halfSearch = 4;
    const double colFracs[3] = {0.25, 0.5, 0.75};

    int nOk = 0;
    double sumDR = 0, sumDA = 0, sumPk = 0;
    std::vector<float> surf(static_cast<size_t>(2 * win - 1) * (2 * win - 1));
    const int outDim = 2 * win - 1;

    for (double cf : colFracs) {
        int col0 = static_cast<int>(w * cf) - win / 2;
        int row0 = rowC - win / 2;
        if (col0 < 0 || row0 < 0 || col0 + win > w || row0 + win > h)
            continue;
        auto mA = mR.readBandWindow(0, col0, row0, win, win);
        auto sA = sR.readBandWindow(0, col0, row0, win, win);
        if (mA.size() != win * win || sA.size() != win * win)
            continue;
        double eM = 0, eS = 0;
        for (int i = 0; i < win * win; ++i) {
            eM += std::norm(mA[i]);
            eS += std::norm(sA[i]);
        }
        const float maxV = fftAmpCorrelate(mA.constData(), sA.constData(),
                                           surf.data(), win, win);
        if (maxV <= 0 || eM <= 0 || eS <= 0)
            continue;
        // 中心 ±4px 峰搜索 (lag(0,0) 在表面中心)
        const int cC = win - 1, cR = win - 1;
        float best = -1e9f;
        int bc = 0, br = 0;
        for (int dr = -halfSearch; dr <= halfSearch; ++dr)
            for (int dc = -halfSearch; dc <= halfSearch; ++dc) {
                const float v = surf[static_cast<size_t>(cR + dr) * outDim + (cC + dc)];
                if (v > best) { best = v; br = dr; bc = dc; }
            }
        // 抛物线亚像素 (峰滞后 = 残余偏移)
        double dC = 0, dR = 0;
        {
            const int pr = cR + br, pc = cC + bc;
            if (pc > 0 && pc < outDim - 1) {
                const float f0 = surf[static_cast<size_t>(pr) * outDim + pc];
                const float fm = surf[static_cast<size_t>(pr) * outDim + (pc - 1)];
                const float fp = surf[static_cast<size_t>(pr) * outDim + (pc + 1)];
                dC = static_cast<double>(fp - fm) / (2.0 * (2.0 * f0 - fm - fp) + 1e-10);
            }
            if (pr > 0 && pr < outDim - 1) {
                const float f0 = surf[static_cast<size_t>(pr) * outDim + pc];
                const float fm = surf[static_cast<size_t>(pr - 1) * outDim + pc];
                const float fp = surf[static_cast<size_t>(pr + 1) * outDim + pc];
                dR = static_cast<double>(fp - fm) / (2.0 * (2.0 * f0 - fm - fp) + 1e-10);
            }
        }
        const double resR = bc + dC;   // 列滞后 = 残余距离偏移
        const double resA = br + dR;   // 行滞后 = 残余方位偏移
        const double normPk = static_cast<double>(best) / std::sqrt(eM * eS);
        r.postCoregWindowRangeRes.append(resR);
        r.postCoregWindowAziRes.append(resA);
        r.postCoregWindowPeak.append(normPk);
        sumDR += resR; sumDA += resA; sumPk += normPk;
        ++nOk;
    }
    if (nOk > 0) {
        r.postCoregResidualRange   = sumDR / nOk;
        r.postCoregResidualAzimuth = sumDA / nOk;
        r.postCoregPeakValue       = sumPk / nOk;
        r.postCoregWindows         = nOk;
    }
    qDebug().nospace() << "[Step10] post-coreg check: windows=" << nOk
        << " residualR=" << QString::number(r.postCoregResidualRange, 'f', 3)
        << "px residualA=" << QString::number(r.postCoregResidualAzimuth, 'f', 3)
        << "px peak=" << QString::number(r.postCoregPeakValue, 'f', 3);
}

} // namespace

bool QualityEvaluator::execute(PipelineContext& ctx) {
    QualityReport& r = ctx.qualityReport;
    r.totalPoints = ctx.offsetPoints.size();

    int w = ctx.data.masterWidth, h = ctx.data.masterHeight;
    int N = ctx.data.burstCount, L = ctx.data.linesPerBurst;
    bool useBurstPoly = ctx.isTopsar && N > 0 && ctx.burstResults.size() == N;

    // ── 偏移RMSE + 残差 mean/std (区分系统偏差与噪声) ──
    double sumSq = 0, sumSqR = 0, sumSqA = 0; int cnt = 0;
    double sumR = 0, sumA = 0, sumRn = 0, sumRn2 = 0, sumRnA = 0;
    for (const auto& pt : ctx.offsetPoints) {
        if (pt.correlation <= 0) continue;
        double rn = (double)pt.col / w, an = (double)pt.row / h;
        double predR = 0, predA = 0;

        if (useBurstPoly) {
            // TOPSAR ESD: 使用逐burst多项式
            int bIdx = pt.row / L;
            if (bIdx < 0 || bIdx >= N) bIdx = qBound(0, bIdx, N - 1);
            const auto& rP = ctx.burstResults[bIdx].rangePoly;
            const auto& aP = ctx.burstResults[bIdx].aziPoly;
            predR = rP.coeffs[0] + rP.coeffs[1]*rn + rP.coeffs[2]*an
                  + rP.coeffs[3]*rn*an + rP.coeffs[4]*rn*rn + rP.coeffs[5]*an*an;
            predA = aP.coeffs[0] + aP.coeffs[1]*an + aP.coeffs[2]*rn;
        } else {
            predR = ctx.rangePoly.coeffs[0] + ctx.rangePoly.coeffs[1]*rn
                  + ctx.rangePoly.coeffs[2]*an + ctx.rangePoly.coeffs[3]*rn*an
                  + ctx.rangePoly.coeffs[4]*rn*rn + ctx.rangePoly.coeffs[5]*an*an;
            predA = ctx.aziPoly.coeffs[0] + ctx.aziPoly.coeffs[1]*an
                  + ctx.aziPoly.coeffs[2]*rn;
        }
        double resR = (ctx.isTopsar ? pt.measuredRange : pt.rangeOff) - predR, resA = (ctx.isTopsar ? pt.measuredAzimuth : pt.aziOff) - predA;
        sumSq += resR*resR + resA*resA;
        sumSqR += resR*resR; sumSqA += resA*resA;
        sumR += resR; sumA += resA;
        sumRn += rn; sumRn2 += rn * rn; sumRnA += rn * resA;
        ++cnt;
    }
    r.validPoints = cnt;
    r.offsetRmse = cnt > 0 ? std::sqrt(sumSq / cnt) : 0;
    r.rangeRmse  = cnt > 0 ? std::sqrt(sumSqR / cnt) : 0;
    r.aziRmse    = cnt > 0 ? std::sqrt(sumSqA / cnt) : 0;
    if (cnt > 0) {
        const double meanR = sumR / cnt, meanA = sumA / cnt;
        r.rangeOffsetMean = meanR;
        r.aziOffsetMean   = meanA;
        r.rangeOffsetStd  = std::sqrt(std::max(0.0, sumSqR / cnt - meanR * meanR));
        r.aziOffsetStd    = std::sqrt(std::max(0.0, sumSqA / cnt - meanA * meanA));
        // 方位残差-vs-距离斜率: Σ(rn−rn̄)(resA−resĀ)/Σ(rn−rn̄)²
        const double denom = sumRn2 - sumRn * sumRn / cnt;
        if (denom > 1e-12)
            r.aziResidualRangeSlope = (sumRnA - sumRn * meanA) / denom;
    }
    // 模型方位 r 项 (ESD β): 逐 burst 多项式取平均, 否则全局多项式
    {
        double c2 = 0; int nb = 0;
        if (useBurstPoly) {
            for (const auto& br : ctx.burstResults) { c2 += br.aziPoly.coeffs[2]; ++nb; }
            r.aziPolyRangeCoeff = nb > 0 ? c2 / nb : 0.0;
        } else {
            r.aziPolyRangeCoeff = ctx.aziPoly.coeffs[2];
        }
    }
    // 多项式拟合质量 (Step6, ESD 前)
    r.polyRangeRmse = ctx.rangePoly.rmse;
    r.polyAziRmse   = ctx.aziPoly.rmse;

    // ── 平均相关系数 (仅NCC路线有效, FFT路线用多项式RMSE) ──
    // FFT 路线的 pt.correlation 是未归一化的相关峰幅度 (可达 1e8),
    // 直接平均会产生无意义的质量摘要值 — 按路线门控
    int vc = 0; double sumCorr = 0;
    if (ctx.isTopsar || (ctx.strategy && ctx.strategy->coarseCorr == CorrelationMethod::NCC)) {
        for (const auto& pt : ctx.offsetPoints) {
            if (pt.correlation > 0) { sumCorr += pt.correlation; ++vc; }
        }
    }
    r.meanCorrelation = vc > 0 ? sumCorr / vc : 0;

    // ── ESD残差 ──
    r.esdMaxResidual = 0;
    for (double phase : ctx.esdResidualPhases) {
        r.esdPhaseDeltas.append(phase);
        r.esdMaxResidual = qMax(r.esdMaxResidual, std::abs(phase));
    }

    // ── Per-burst RMSE (2D + 距离/方位分离) ──
    for (int b = 0; b < N; ++b) {
        double ss = 0, ssR = 0, ssA = 0; int nc = 0;
        int startRow = ctx.data.burstStartLines.isEmpty()
            ? b * L : ctx.data.burstStartLines[b];
        int endRow = startRow + L;
        for (const auto& pt : ctx.offsetPoints) {
            if (pt.row < startRow || pt.row >= endRow || pt.correlation <= 0) continue;
            double rn = (double)pt.col / w, an = (double)pt.row / h;
            double pR = 0, pA = 0;
            if (useBurstPoly) {
                const auto& rP = ctx.burstResults[b].rangePoly;
                const auto& aP = ctx.burstResults[b].aziPoly;
                pR = rP.coeffs[0] + rP.coeffs[1]*rn + rP.coeffs[2]*an
                   + rP.coeffs[3]*rn*an + rP.coeffs[4]*rn*rn + rP.coeffs[5]*an*an;
                pA = aP.coeffs[0] + aP.coeffs[1]*an + aP.coeffs[2]*rn;
            } else {
                pR = ctx.rangePoly.coeffs[0] + ctx.rangePoly.coeffs[1]*rn
                   + ctx.rangePoly.coeffs[2]*an + ctx.rangePoly.coeffs[3]*rn*an
                   + ctx.rangePoly.coeffs[4]*rn*rn + ctx.rangePoly.coeffs[5]*an*an;
                pA = ctx.aziPoly.coeffs[0] + ctx.aziPoly.coeffs[1]*an
                   + ctx.aziPoly.coeffs[2]*rn;
            }
            const double dr = (ctx.isTopsar ? pt.measuredRange : pt.rangeOff) - pR, da = (ctx.isTopsar ? pt.measuredAzimuth : pt.aziOff) - pA;
            ss += dr*dr + da*da; ssR += dr*dr; ssA += da*da; ++nc;
        }
        r.perBurstRmse.append(nc > 0 ? std::sqrt(ss / nc) : 0);
        r.perBurstRangeRmse.append(nc > 0 ? std::sqrt(ssR / nc) : 0);
        r.perBurstAziRmse.append(nc > 0 ? std::sqrt(ssA / nc) : 0);
    }

    // ── 完成标志 + 配准后互相关验证 ──
    r.esdDone = ctx.esdApplied;
    r.resamplingDone = QFileInfo::exists(ctx.outputPath);
    postCoregCheck(ctx, r);

    // ── 质量等级 ──
    // 多项式RMSE <0.05为GOOD, <0.5为OK, >=0.5为POOR
    double polyRmse = ctx.rangePoly.rmse;  // Step6拟合时计算好的
    QString level = (ctx.isTopsar && cnt < 3) ? "UNVERIFIED" : (polyRmse < 0.05) ? "GOOD" : (polyRmse < 0.5 ? "OK" : "POOR");
    if (ctx.isTopsar) {
        const bool weak=r.postCoregWindows<qMax(3,2*N) || r.verifiedBursts*2<=N;
        const bool large=std::abs(r.postCoregResidualAzimuth)>0.1 || std::abs(r.postCoregResidualRange)>0.1;
        level=weak ? "UNVERIFIED" : large ? "CHECK_OFFSETS" :
              ctx.strategy && ctx.strategy->useFine && !r.amplitudeConverged ? "NOT_CONVERGED" :
              ctx.esdApplied ? "AMPLITUDE_OK_CHECK_PHASE" : "AMPLITUDE_ONLY";
        qDebug() << "[Step10] ESD applied" << ctx.esdApplied << "status" << level;
    }
    r.validationStatus=level;
    qDebug() << QStringLiteral("[Step10] Quality: polyRMSE=%1 (%2) offsetRMSE=%3 ESDmax=%4 pts=%5/%6"
                               " meanR=%7 stdA=%8 slopeA_r=%9 postCoregR=%10/A=%11")
        .arg(polyRmse, 0, 'f', 4).arg(level)
        .arg(r.offsetRmse, 0, 'f', 4).arg(r.esdDone ? QString::number(r.esdMaxResidual,'f',4) : QStringLiteral("N/A"))
        .arg(r.validPoints).arg(r.totalPoints)
        .arg(r.rangeOffsetMean, 0, 'f', 4).arg(r.aziOffsetStd, 0, 'f', 4)
        .arg(r.aziResidualRangeSlope, 0, 'f', 4)
        .arg(r.postCoregResidualRange, 0, 'f', 3)
        .arg(r.postCoregResidualAzimuth, 0, 'f', 3);
    return true;
}
