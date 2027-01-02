#include <QJsonObject>
#include "algorithms/Registration/steps/QualityEvaluator.h"
#include "algorithms/Registration/steps/EsdCorrector.h"
#include "sensors/Sentinel1/TOPS/TopsMath.h"
#include "sensors/Sentinel1/SentinelDataReader.h"
#include "algorithms/Registration/PipelineContext.h"
#include "algorithms/Registration/Correlation.h"
#include "io/GeoTIFF/GdalSlcReader.h"
#include <QDebug>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
// Sample local complex coherence before any amplitude acceptance test.
// Read the persisted complex samples directly. No second carrier correction.
void sampleCoherence(int n,
                     const QVector<std::complex<float>>& m,
                     const QVector<std::complex<float>>& s,
                     std::vector<tops::Observation>& blocks) {
    for (int r=0;r+8<=n;r+=8) for (int c=0;c+8<=n;c+=8) {
        double mm=0,ss=0;
        std::complex<double> sum{};
        int good=0;
        for (int j=r;j<r+8;++j) for (int i=c;i<c+8;++i) {
            const int k=j*n+i;
            if (!std::norm(m[k]) || !std::norm(s[k])) continue;
            const std::complex<double> ref=m[k], sec=s[k];
            sum+=ref*std::conj(sec);
            mm+=std::norm(ref); ss+=std::norm(sec); ++good;
        }
        if (good>=48 && mm>0 && ss>0) {
            const double rho=std::abs(sum)/std::sqrt(mm*ss);
            if (std::isfinite(rho)) blocks.push_back({std::min(1.,rho),1});
        }
    }
}


double absP95(std::vector<double> a) {
    for(auto& v:a) v=std::abs(v);
    std::sort(a.begin(),a.end());
    return a.empty() ? -1 : a[size_t(std::ceil(0.95*a.size()))-1];
}

struct CircularStats {
    std::vector<double> phases;
    std::complex<double> sum{};
    void add(double p) { phases.push_back(p); sum+=std::polar(1.,p); }
    double deviation() const {
        return std::sqrt(-2*std::log(std::clamp(std::abs(sum)/phases.size(),1e-15,1.)));
    }
};

// Estimate on the middle half of each range bin in Step8. Verify only
// the left quarter here, reading the actual output after sinc + reramp.
void verifySeams(PipelineContext& ctx,QualityReport& report,GdalSlcReader& master,
                 GdalSlcReader& output,bool cache) {
    const int L=ctx.data.linesPerBurst, N=ctx.data.burstCount;
    const int width=qMin(ctx.data.masterWidth,ctx.data.slaveWidth);
    if (N<2 || width<64 || L<=0) return;
    const double hz=ctx.data.masterAzimuthFrequency>0 ? ctx.data.masterAzimuthFrequency : ctx.params->masterPrf;
    if (!(hz>0 && std::isfinite(hz))) return;
    const auto& band=*ctx.masterBand;
    const auto& anx=band.burstAzimuthAnxTimes;
    const auto& times=band.burstAzimuthTimes;
    CircularStats all;
    for(int b=1;b<N;++b) {
        double cycle=anx.size()>b ? anx[b]-anx[b-1] : 0;
        if(!(cycle>0) && times.size()>b) cycle=times[b-1].msecsTo(times[b])*0.001;
        cycle=ctx.masterCycle(b,cycle);
        const double fraction=cycle*hz-std::round(cycle*hz);
        const int overlap=tops::overlap(L,cycle,hz);
        CircularStats seam;
        const int bins=ctx.seamBins(b);
        const int h=qMax(0,overlap-8);
        for(int j=0;j<bins && h>=8;++j) {
            const auto win=ctx.seamSample(b,bins,j,tops::SeamZone::Final);
            const int x=win.x,w=win.width;
            auto read=[&](int y) {
                QVector<std::complex<float>> m(w*h);
                if(cache) {
                    if(!ctx.masterSdr->readWindow(x,y,w,h,m.data())) m.clear();
                } else m=master.readBandWindow(0,x,y,w,h);
                auto s=output.readBandWindow(0,x,y,w,h);
                if(m.size()!=w*h || s.size()!=w*h) m.clear();
                for(int i=0;i<m.size();++i) m[i]*=std::conj(s[i]);
                return m;
            };
            auto a=read(b*L-overlap+4),d=read(b*L+4);
            if(a.isEmpty() || d.isEmpty()) continue;
            std::complex<double> sum{};
            double aa=0,dd=0;
            int count=0;
            for(int i=0;i<a.size();++i) {
                const std::complex<double> u=tops::aligned(a,i,w,fraction),v=d[i];
                if(!(std::norm(u)>0 && std::norm(v)>0)) continue;
                sum+=u*std::conj(v); aa+=std::norm(u); dd+=std::norm(v); ++count;
            }
            if(count<128 || !std::isfinite(aa*dd) || !(std::abs(sum)>=0.3*std::sqrt(aa*dd))) continue;
            seam.add(std::arg(sum));
        }
        QJsonObject row{{"seam",b},{"validBins",int(seam.phases.size())},{"bins",bins}};
        if(seam.phases.size()>=2) {
            ++report.phaseSeams;
            for (double phase:seam.phases) all.add(phase);
            row["meanRad"]=std::arg(seam.sum);
            row["circularStdRad"]=seam.deviation();
            row["absP95Rad"]=absP95(seam.phases);
            if (seam.deviation()>=0.5 || absP95(seam.phases)>=0.6) report.seamWarning=true;
        }
        // Opposite, concentrated jumps either side of a common burst
        // are diagnostic only. Never force the data phase to zero.
        if (!report.seamChecks.isEmpty() && row.contains("meanRad")) {
            const auto prev=report.seamChecks.last().toObject();
            double left=prev.value("meanRad").toDouble(), right=row.value("meanRad").toDouble();
            if (left*right<0 && std::min(std::abs(left),std::abs(right))>0.35 &&
                std::abs(left+right)<0.25 && prev.value("circularStdRad").toDouble()<0.15 &&
                row.value("circularStdRad").toDouble()<0.15) {
                row["suspectBurst"]=b;
                row["oppositeJumpRad"]=(right-left)*0.5;
                report.seamWarning=true;
                qWarning()<<"[PostESD] opposite jumps around burst"<<b<<left<<right;
            }
        }
        report.seamChecks.append(row);
        qDebug()<<"[PostESD]"<<row;
    }
    if(all.phases.size()>=2) {
        report.postPhaseStd=all.deviation();
        report.postPhaseP95=absP95(all.phases);
    }
    qDebug()<<"[PostESD] applied"<<ctx.esdApplied<<"verified seams"<<report.phaseSeams<<"/"<<N-1
            <<"circular std / abs P95 (rad)"<<report.postPhaseStd<<report.postPhaseP95;
}

struct OffsetSample { int col,row; double x,y,dr,da; };

// Compare only points on the same transect. Missing windows must not turn
// an along-track drift into an apparent cross-track slope, or vice versa.
QJsonObject localTrend(const std::vector<OffsetSample>& pts,bool along,bool az,bool& warning) {
    std::vector<double> slopes,changes;
    for (int line=0;line<5;++line) {
        std::vector<tops::Sample> samples;
        for (auto p:pts) if ((along ? p.col : p.row)==line)
            samples.push_back({along ? p.y : p.x,az ? p.da : p.dr});
        auto fit=tops::robustTrend(samples);
        if (!fit.valid || fit.span<0.45) continue;
        slopes.push_back(fit.slope);
        changes.push_back(fit.slope*fit.span);
    }
    QJsonObject out{{"lines",int(slopes.size())}};
    if (slopes.size()<3) return out;
    const double change=tops::midpointMedian(changes);
    int agree=0;
    for (double d:changes) if (change*d>0) ++agree;
    const bool flag=std::abs(change)>0.02 && 4*agree>=3*int(changes.size());
    out["pxPerNormalizedAxis"]=tops::midpointMedian(slopes);
    out["sampledChangePx"]=change;
    out["agree"]=agree;
    out["warning"]=flag;
    warning=warning || flag;
    return out;
}

QJsonObject acrossBursts(const std::vector<tops::Sample>& pts,int total,bool& warning) {
    QJsonObject out{{"bursts",int(pts.size())}};
    auto fit=tops::robustTrend(pts);
    if (!fit.valid || pts.size()<4 || fit.span*2<total-1) return out;
    const double limit=std::max(0.02,4.5*fit.mad);
    QJsonArray unusual;
    for (auto p:pts) {
        const double residual=p.y-fit.at(p.x);
        if (std::abs(residual)>limit)
            unusual.append(QJsonObject{{"burst",int(p.x)},{"departurePx",residual}});
    }
    const double change=fit.span*fit.slope;
    const bool flag=std::abs(change)>limit || !unusual.isEmpty();
    out["pxPerBurst"]=fit.slope;
    out["sampledChangePx"]=change;
    out["residualMadPx"]=fit.mad;
    out["limitPx"]=limit;
    out["departures"]=unusual;
    out["warning"]=flag;
    warning=warning || flag;
    return out;
}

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
    r.resamplingDone=true;
    if (ctx.isTopsar) {
        // Held-out locations, distinct from the fitting grid. Compare the actual
        // resampled output against master amplitudes using signed ZNCC lags.
        const int L=ctx.data.linesPerBurst, W=ctx.data.masterWidth;
        verifySeams(ctx,r,mR,sR,cache);
        r.esdLoop["phaseTrace"]=EsdCorrector::trace(ctx,mR,sR);
        qDebug()<<"[DFT] accepted / candidates"<<r.dftAccepted<<r.dftCandidates<<"rejected"<<r.dftRejected;
        const int n=qMin(192,qMin(L/2,W/6));
        if (n<32) return;
        std::vector<tops::Observation> along,across,blocks;
        std::vector<tops::Sample> burstR,burstA;
        QJsonArray flagged;
        double sum=0;
        for (int b=0;b<ctx.data.burstCount;++b) {
            const int rows=L>=5*n ? 5 : 1;
            int verified=0;
            std::vector<double> dr,da;
            std::vector<OffsetSample> points;
            QJsonArray windows;
            for(int j=0;j<rows;++j) for (int i=1;i<=5;++i) {
                const int y=b*L+(rows==1 ? int(0.42*L) : (j+1)*L/6)-n/2;
                // Move the centre column away from the refinement patch for full-size SLC.
                const int x=(i==3 && W>=12*n ? int(0.46*W) : W*i/6)-n/2;
                QVector<std::complex<float>> a(n*n);
                if (cache) {
                    if (!ctx.masterSdr->readWindow(x,y,n,n,a.data())) continue;
                } else a=mR.readBandWindow(0,x,y,n,n);
                auto z=sR.readBandWindow(0,x,y,n,n);
                if (a.size()!=n*n || z.size()!=n*n) continue;
                sampleCoherence(n,a,z,blocks);
                auto peak=tops::rangePeak(a.constData(),z.constData(),n,6,ctx.params->correlationThreshold);
                if (!(peak.weight>0)) continue;
                across.push_back({peak.shift,peak.weight});
                along.push_back({peak.azimuth,peak.weight});
                r.postCoregWindowRangeRes.append(peak.shift);
                r.postCoregWindowAziRes.append(peak.azimuth);
                r.postCoregWindowPeak.append(peak.weight);
                dr.push_back(peak.shift); da.push_back(peak.azimuth);
                points.push_back({i-1,j,double(x+n/2)/W,double(y+n/2-b*L)/L,peak.shift,peak.azimuth});
                windows.append(QJsonObject{{"x",x+n/2},{"localY",y+n/2-b*L},
                    {"rangePx",peak.shift},{"azimuthPx",peak.azimuth},{"zncc",peak.weight}});
                sum+=peak.weight;
                ++verified;
            }
            QJsonObject row{{"burst",b+1},{"windows",verified}};
            if (verified>=rows*2) {
                auto summary=[&](std::vector<double> values) {
                    std::sort(values.begin(),values.end());
                    int count=int(values.size());
                    const double median=0.5*(values[count/2]+values[(count-1)/2]);
                    double sum=0,sq=0,maxAbs=0;
                    for(auto& v:values) {
                        sum+=v; sq+=v*v; maxAbs=std::max(maxAbs,std::abs(v));
                        v=std::abs(v-median);
                    }
                    std::sort(values.begin(),values.end());
                    const double mean=sum/count;
                    return QJsonObject{{"median",median},{"mean",mean},{"maxAbs",maxAbs},
                        {"mad",0.5*(values[count/2]+values[(count-1)/2])},
                        {"std",std::sqrt(std::max(0.,sq/count-mean*mean))}};
                };
                row["rangePx"]=summary(dr);
                row["azimuthPx"]=summary(da);
                burstR.push_back({double(b+1),tops::midpointMedian(dr)});
                burstA.push_back({double(b+1),tops::midpointMedian(da)});
                bool flag=false;
                QJsonObject trends;
                trends["rangeAcross"]=localTrend(points,false,false,flag);
                trends["rangeAlong"]=localTrend(points,true,false,flag);
                trends["azimuthAcross"]=localTrend(points,false,true,flag);
                trends["azimuthAlong"]=localTrend(points,true,true,flag);
                row["trends"]=trends;
                if (flag) flagged.append(b+1);
                ++r.verifiedBursts;
                row["rangeAbsP95Px"]=absP95(dr);
                row["azimuthAbsP95Px"]=absP95(da);
            }
            qDebug()<<"[PostOffset]"<<row;
            row["samples"]=windows;
            if (b<ctx.burstResults.size()) {
                const auto& br=ctx.burstResults[b];
                const auto& q=br.aziPoly.coeffs;
                row["finalAzimuthPolyPx"]=QJsonArray{q[0],q[1],q[2]};
                row["esdShiftPx"]=br.esdShift;
            }
            r.burstChecks.append(row);
            qDebug() << "[Step10] burst" << b+1 << "verified windows" << verified << "/" << rows*5;
        }
        r.trendWarning=!flagged.isEmpty();
        r.offsetTrends["localWarnings"]=flagged;
        r.offsetTrends["range"]=acrossBursts(burstR,ctx.data.burstCount,r.trendWarning);
        r.offsetTrends["azimuth"]=acrossBursts(burstA,ctx.data.burstCount,r.trendWarning);
        qDebug()<<"[Trend]"<<r.offsetTrends<<"warning"<<r.trendWarning;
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
    // Keep only upstream measurements when repeating QA on the same output.
    const auto& input=ctx.qualityReport;
    QualityReport r;
    r.azimuthGeometry=input.azimuthGeometry; r.esdLoop=input.esdLoop;
    r.dftRejected=input.dftRejected; r.dftAccepted=input.dftAccepted; r.dftCandidates=input.dftCandidates;
    r.refinementPass=input.refinementPass; r.amplitudeConverged=input.amplitudeConverged;
    r.refinementRange=input.refinementRange; r.refinementAzimuth=input.refinementAzimuth;
    r.esdBins=input.esdBins; r.esdSupport=input.esdSupport; r.esdSeams=input.esdSeams;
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
    r.resamplingDone = false;
    postCoregCheck(ctx, r);

    // ── 质量等级 ──
    // 多项式RMSE <0.05为GOOD, <0.5为OK, >=0.5为POOR
    double polyRmse = ctx.rangePoly.rmse;  // Step6拟合时计算好的
    QString level = (ctx.isTopsar && cnt < 3) ? "UNVERIFIED" : (polyRmse < 0.05) ? "GOOD" : (polyRmse < 0.5 ? "OK" : "POOR");
    if (ctx.isTopsar) {
        const bool weak=r.postCoregWindows<qMax(3,2*N) || r.verifiedBursts*2<=N;
        const bool large=std::abs(r.postCoregResidualAzimuth)>0.1 || std::abs(r.postCoregResidualRange)>0.1;
        r.seamWarning=r.seamWarning || r.postPhaseStd>=0.5 || r.postPhaseP95>=0.6;
        r.phaseStatus=N<2 ? "NO_OVERLAP" :
            r.seamWarning ? "CHECK_SEAM_PHASE" :
            r.phaseSeams*2<=N-1 || r.postPhaseStd<0 ? "PHASE_UNVERIFIED" :
            r.phaseSeams==N-1 ? "SAMPLED_SEAMS_OK" : "PARTIAL_SEAM_COVERAGE";
        const auto trace=r.esdLoop.value("phaseTrace").toObject();
        const bool ioError=trace["ioReadErrors"].toInt()>0 || trace["ioChanges"].toInt()>0;
        level=ioError ? "CHECK_OUTPUT_IO" : weak ? "UNVERIFIED" : large ? "CHECK_OFFSETS" :
              ctx.strategy && ctx.strategy->useFine && !r.amplitudeConverged ? "NOT_CONVERGED" :
              r.seamWarning ? "CHECK_SEAM_PHASE" :
              r.esdLoop["timingWarning"].toBool() ? "CHECK_TIMING" :
              r.trendWarning ? "CHECK_LOCAL_GEOMETRY" :
              ctx.esdApplied ? r.phaseStatus : QStringLiteral("AMPLITUDE_ONLY");
        qDebug()<<"[Step10] ESD applied"<<ctx.esdApplied<<"status"<<level
                <<"phase"<<r.phaseStatus<<"verified"<<r.phaseSeams<<"/"<<qMax(0,N-1);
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
    ctx.qualityReport=std::move(r);
    return true;
}
