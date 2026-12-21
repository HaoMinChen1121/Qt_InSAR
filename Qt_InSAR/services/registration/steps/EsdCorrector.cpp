#include "EsdCorrector.h"
#include "../PipelineContext.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <QDebug>
#include <QtGlobal>
#include <cmath>
#include <complex>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include "TopsMath.h"
#include "algorithms/Correlation.h"
#include "algorithms/SincInterpolator.h"
#include "algorithms/DerampCore.h"

namespace {
using Complex = std::complex<double>;
using Window = QVector<std::complex<float>>;

// Patch-level offset refinement. Every pass samples the original deramped
// secondary, never the previous interpolation. The full TIFF is written once.
bool refineOffsets(PipelineContext& ctx, double hz, double kt) {
    auto& report=ctx.qualityReport;
    const int L=ctx.data.linesPerBurst, N=ctx.data.burstCount;
    const int W=ctx.data.masterWidth, sw=ctx.data.slaveWidth;
    const int n=qMin(160,qMin(ctx.params->fineWindowSize,qMin(W/6,L/3)));
    if (n<48 || L!=ctx.slaveBand->linesPerBurst) return false;
    const int k=qBound(4,ctx.params->sincWindowSize,16), side=n+2*k;
    QVector<QVector<float>> lut;
    initSincLUT(k,ctx.params->sincBeta,lut);
    const auto& band=*ctx.slaveBand;
    auto best=ctx.burstResults;
    double bestError=1e9;
    for (int pass=1;pass<=4;++pass) {
        std::vector<tops::Observation> rg,az;
        for (int b=0;b<N;++b) {
            std::vector<tops::Observation> localR,localA;
            const auto& p=ctx.burstResults[b].rangePoly.coeffs;
            const auto& q=ctx.burstResults[b].aziPoly.coeffs;
            for (int i=0;i<5;++i) {
                const int cx=(2*i+1)*W/10, cy=b*L+(i%2?L/3:2*L/3);
                const double t=double(cx)/W,a=double(cy)/ctx.data.masterHeight;
                const double dx=p[0]+p[1]*t+p[2]*a+p[3]*a*t+p[4]*t*t+p[5]*a*a;
                const double dy=q[0]+q[1]*a+q[2]*t;
                if (!std::isfinite(dx) || !std::isfinite(dy)) continue;
                const int mx=cx-n/2,my=cy-n/2;
                const int sx=mx+int(std::floor(dx))-k;
                const int sy=ctx.slaveRowFor(my)+int(std::floor(dy))-k;
                const int base=ctx.slaveRowFor(b*L);
                if (sx<0 || sx+side>sw || sy<base || sy+side>base+L) continue;
                Window m(n*n),s(side*side),tmp(n*side),aligned(n*n);
                if (ctx.useBurstCache) {
                    if (!ctx.masterSdr->readWindow(mx,my,n,n,m.data()) ||
                        !ctx.slaveSdr->readWindow(sx,sy,side,side,s.data())) continue;
                } else {
                    m=ctx.masterReader->readBandWindow(0,mx,my,n,n);
                    s=ctx.slaveReader->readBandWindow(0,sx,sy,side,side);
                    if (m.size()!=n*n || s.size()!=side*side) continue;
                    tops::BurstCarrier model{sw,L,hz,kt,band.nearRange,band.rangeSpacing,band.azimuthFmRate};
                    ctx.attachPhase(model,base/L);
                    for(int y=0;y<side;++y) for(int x=0;x<side;++x)
                        s[y*side+x]*=std::complex<float>(std::polar(1.,model.phase(sx+x,sy-base+y)));
                }
                const auto& wx=lut[int((dx-std::floor(dx))*lut.size())];
                const auto& wy=lut[int((dy-std::floor(dy))*lut.size())];
                const auto* source=s.constData();
                auto* horizontal=tmp.data();
                auto* out=aligned.data();
                for (int y=0;y<side;++y) for (int x=0;x<n;++x)
                    for (int j=0;j<=2*k;++j) horizontal[y*n+x]+=source[y*side+x+j]*wx[j];
                for (int y=0;y<n;++y) for (int x=0;x<n;++x)
                    for (int j=0;j<=2*k;++j) out[y*n+x]+=horizontal[(y+j)*n+x]*wy[j];
                auto pk=tops::rangePeak(m.constData(),out,n,3,ctx.params->correlationThreshold);
                if (pk.weight<=0 || std::abs(pk.shift)>0.5 || std::abs(pk.azimuth)>0.5) continue;
                ++report.dftCandidates;
                const char* reason=nullptr;
                if (refineTopsDft(m.constData(),out,n,pk.shift,pk.azimuth,&reason)) ++report.dftAccepted;
                else {
                    const auto key=QString::fromLatin1(reason);
                    report.dftRejected[key]=report.dftRejected.value(key).toInt()+1;
                }
                localR.push_back({pk.shift,pk.weight});
                localA.push_back({pk.azimuth,pk.weight});
            }
            if (localR.size()<2) continue;
            rg.push_back({tops::median(localR),1});
            az.push_back({tops::median(localA),1});
        }
        const double dr=tops::median(rg), da=tops::median(az);
        int votes=0;
        for (size_t j=0;j<rg.size();++j)
            if (std::abs(rg[j].shift-dr)<0.1 && std::abs(az[j].shift-da)<0.1) ++votes;
        qDebug()<<"[Refine] pass"<<pass<<"residual R/A (px)"<<dr<<da<<"support"<<votes<<"/"<<N;
        if (votes*2<=N) break;
        const double error=std::max(std::abs(dr),std::abs(da));
        if (error>=bestError) break;
        bestError=error;
        best=ctx.burstResults;
        report.refinementPass=pass;
        report.refinementRange=dr;
        report.refinementAzimuth=da;
        if (error<=0.02 || error>0.25) break;
        for (auto& model:ctx.burstResults) {
            model.rangePoly.coeffs[0]+=dr;
            model.aziPoly.coeffs[0]+=da;
        }
    }
    ctx.burstResults=best;
    report.amplitudeConverged=bestError<=0.02;
    return report.amplitudeConverged;
}

double cycleSeconds(const SarBandDescriptor& band, int b) {
    const auto& anx = band.burstAzimuthAnxTimes;
    if (anx.size() > b && anx[b] > anx[b-1]) return anx[b] - anx[b-1];
    const auto& t = band.burstAzimuthTimes;
    if (t.size() > b && t[b-1].isValid() && t[b].isValid())
        return t[b-1].msecsTo(t[b]) * 0.001;
    return 0;
}

// Within each matched burst the same local line is the origin of the
// azimuth model. Global TIFF indices are used only for reading.
bool interferogram(PipelineContext& ctx, int b, int top, int h, int x, int w,
                   double hz, double kt, QVector<Complex>& out) {
    const int L = ctx.data.linesPerBurst, W = ctx.data.masterWidth;
    const int my = b*L + top, sy = ctx.slaveRowFor(my);
    Window m(w*h), s(w*h);
    if (ctx.useBurstCache) {
        if (!ctx.masterSdr->readWindow(x,my,w,h,m.data()) ||
            !ctx.slaveSdr->readWindow(x,sy,w,h,s.data())) return false;
    } else {
        m = ctx.masterReader->readBandWindow(0,x,my,w,h);
        s = ctx.slaveReader->readBandWindow(0,x,sy,w,h);
        if (m.size()!=w*h || s.size()!=w*h) return false;
    }
    const auto& band = *ctx.slaveBand;
    const int sw = ctx.data.slaveWidth;
    tops::BurstCarrier carrier{sw,L,hz,kt,band.nearRange,band.rangeSpacing,band.azimuthFmRate};
    ctx.attachPhase(carrier,sy/L);
    if (!ctx.useBurstCache) {
        for (int r=0; r<h; ++r) for (int c=0; c<w; ++c)
            s[r*w+c] *= std::polar(1.f, float(carrier.phase(x+c,top+r)));
    }
    out.fill(Complex{}, w*h);
    const auto& br = ctx.burstResults[b];
    const auto& p = br.rangePoly.coeffs;
    const auto& q = br.aziPoly.coeffs;
    for (int r=0; r<h; ++r) {
        const double a = double(my+r)/ctx.data.masterHeight;
        for (int c=0; c<w; ++c) {
            const double t = double(x+c)/W;
            const double v = r+q[0]+q[1]*a+q[2]*t;
            if (!(v>=0 && v<h-1)) continue;
            const int j=int(v);
            const double fy=v-j;
            const double u = c+p[0]+p[1]*t+p[2]*a+p[3]*a*t+p[4]*t*t+p[5]*a*a;
            if (!(u>=0 && u<w-1)) continue;
            const int i = int(u), k = j*w+i;
            const double fx = u-i;
            if (!std::norm(s[k]) || !std::norm(s[k+1]) ||
                !std::norm(s[k+w]) || !std::norm(s[k+w+1])) continue;
            Complex z = (1-fy)*((1-fx)*Complex(s[k])+fx*Complex(s[k+1]))
                        + fy*((1-fx)*Complex(s[k+w])+fx*Complex(s[k+w+1]));
            // Only the ESD measurement needs the original slave phase.
            z *= std::polar(1.0,-carrier.phase(x+u,top+v));
            out[r*w+c] = Complex(m[r*w+c])*std::conj(z);
        }
    }
    return true;
}
}

bool EsdCorrector::execute(PipelineContext& ctx) {
    if (!ctx.isTopsar) return true;
    const int N=ctx.data.burstCount, L=ctx.data.linesPerBurst, W=ctx.data.masterWidth;
    ctx.qualityReport.dftRejected=QJsonObject{};
    ctx.qualityReport.refinementPass=0;
    ctx.qualityReport.dftAccepted=ctx.qualityReport.dftCandidates=0;
    ctx.qualityReport.amplitudeConverged=false;
    ctx.qualityReport.esdBins=ctx.qualityReport.esdSupport=ctx.qualityReport.esdSeams=0;
    ctx.esdApplied = false;
    ctx.esdResidualPhases.clear();
    ctx.burstResults.clear();
    ctx.burstResults.resize(N);
    for (int b=0; b<N; ++b) {
        auto& br = ctx.burstResults[b];
        br.burstIndex=b;
        br.rangePoly=ctx.rangePoly;
        br.aziPoly=ctx.aziPoly;
        if (b < ctx.geometryAzimuth.size()) br.aziPoly=ctx.geometryAzimuth[b];
        else if (b < ctx.initialOffsets.size()) {
            br.aziPoly.coeffs[0]=ctx.initialOffsets[b].aziOff;
            br.aziPoly.coeffs[1]=br.aziPoly.coeffs[2]=0;
        }
    }
    if (!ctx.strategy || (!ctx.strategy->useFine && ctx.strategy->azimuthCorrection!=AzimuthCorrection::ESD)) return true;
    if (N<2 && !ctx.strategy->useFine) return true;
    const auto& band = *ctx.slaveBand;
    const int sw = ctx.data.slaveWidth;
    const double hz = ctx.data.masterAzimuthFrequency>0 ? ctx.data.masterAzimuthFrequency : ctx.params->masterPrf;
    if (!(hz>0) || qMin(W,sw)<64 || L!=band.linesPerBurst ||
        (ctx.useBurstCache && qEnvironmentVariableIntValue("INSAR_SLAVE_PROFILE")==1)) {
        qWarning() << "[ESD] incompatible timing, grid or phase profile, retaining geometry";
        return true;
    }
    double kt = ctx.derampRate;
    if (ctx.xmlPhase.empty() && !ctx.useBurstCache) {
        const int width = qMin(sw,512);
        const auto data = ctx.slaveReader->readBandWindow(0,(sw-width)/2,ctx.slaveRowFor((N/2)*L),width,L);
        double confidence=0;
        if (data.size()==width*L) {
            const double estimate = sar::measureAzimuthFmRateAos(data.constData(),width,L,hz,L*0.5,&confidence);
            kt = confidence>0.2 ? estimate : band.azimuthFmRate;
        }
    }
    if (ctx.xmlPhase.empty() && (!std::isfinite(kt) || std::abs(kt)<1e-6)) {
        qWarning() << "[ESD] missing deramp rate";
        return true;
    }
    if (ctx.strategy->useFine && !refineOffsets(ctx,hz,kt)) {
        qWarning()<<"[Refine] no convergence within 0.02 px; retaining best grid, ESD skipped";
        return true;
    }
    if (N<2 || ctx.strategy->azimuthCorrection!=AzimuthCorrection::ESD) return true;
    std::vector<int> seams;
    std::vector<tops::Observation> obs;
    std::vector<double> scales;
    for (int b=1; b<N; ++b) {
        if (mCancelled) return false;
        const double cycle = ctx.masterCycle(b,cycleSeconds(*ctx.masterBand,b));
        const double fraction=cycle*hz-std::round(cycle*hz);
        const int overlap = tops::overlap(L,cycle,hz);
        const int cap=ctx.params->esdOverlapLines;
        const int h=cap>0 ? qMin(cap,overlap) : overlap;
        if (h<4) continue;
        const int skip=(overlap-h)/2;
        const int common=qMin(W,sw);
        const int bins=qMin(16,common/64);
        for (int bin=0; bin<bins; ++bin) {
            const int w=qMin(512,(common/bins)/2);
            const int x=(2*bin+1)*common/(2*bins)-w/2;
            QVector<Complex> a,d;
            if (!interferogram(ctx,b-1,L-overlap+skip,h,x,w,hz,kt,a) ||
                !interferogram(ctx,b,skip,h,x,w,hz,kt,d)) continue;
            Complex sum{};
            double aa=0, dd=0;
            int count=0;
            for (int k=0; k<a.size(); ++k) {
                const auto u=tops::aligned(a,k,w,fraction);
                if (!std::norm(u) || !std::norm(d[k])) continue;
                sum += u*std::conj(d[k]);
                aa += std::norm(u); dd += std::norm(d[k]); ++count;
            }
            if (count<128 || !(aa>0 && dd>0)) continue;
            const double coherence=std::abs(sum)/std::sqrt(aa*dd);
            if (!(coherence>=0.3)) continue;
            double df=ctx.params->deltaFdoppler;
            if(!ctx.xmlPhase.empty()) {
                // Difference of the two raw instantaneous frequencies at
                // the mapped overlap centre. Account for both offset axes.
                auto frequency=[&](int burst,double row) {
                    const auto& br=ctx.burstResults[burst];
                    const auto& p=br.rangePoly.coeffs; const auto& q=br.aziPoly.coeffs;
                    const double col=x+w*0.5, t=col/W, a=(burst*L+row)/ctx.data.masterHeight;
                    const double sx=col+p[0]+p[1]*t+p[2]*a+p[3]*t*a+p[4]*t*t+p[5]*a*a;
                    const double sy=row+q[0]+q[1]*a+q[2]*t;
                    const auto& c=ctx.xmlPhase.at(ctx.slaveRowFor(burst*L)/L)[qBound(0,qRound(sx),sw-1)];
                    return c.kt*(sy/ctx.xmlHz-c.reference)+c.dc;
                };
                const double y=skip+(h-1)*0.5;
                df=frequency(b-1,y+cycle*hz)-frequency(b,y);
            } else if(df==0) {
                df=-tops::rate(x+w*0.5,sw,band.nearRange,band.rangeSpacing,kt,band.azimuthFmRate)*cycle;
            }
            if (!std::isfinite(df) || std::abs(df)<1e-6) continue;
            const double shift=tops::azShift(std::arg(sum),df,hz);
            if (!std::isfinite(shift) || std::abs(shift)>0.5) continue;
            seams.push_back(b);
            obs.push_back({shift,coherence*coherence});
            scales.push_back(2*M_PI*df/hz);
        }
        qDebug() << "[ESD] seam" << b << "overlap lines" << overlap << "used" << h << "fractional line" << fraction;
    }
    // Each seam casts one vote, regardless of how many bright bins it contains.
    std::vector<tops::Observation> seamVotes;
    for (int b=1;b<N;++b) {
        std::vector<tops::Observation> local;
        for (size_t i=0;i<obs.size();++i) if (seams[i]==b) local.push_back(obs[i]);
        if (!local.empty()) seamVotes.push_back({tops::median(local),1});
    }
    const double shift=tops::median(seamVotes);
    int support=0;
    std::vector<int> hits(N),total(N);
    for (size_t i=0;i<obs.size();++i) {
        ++total[seams[i]];
        if (std::abs((obs[i].shift-shift)*scales[i])<0.6) {
            ++support;
            ++hits[seams[i]];
        }
    }
    auto& report=ctx.qualityReport;
    report.esdBins=int(obs.size());
    report.esdSupport=support;
    report.esdSeams=0;
    for (int b=1;b<N;++b) if (hits[b]*2>total[b]) ++report.esdSeams;
    qDebug()<<"[ESD] supporting bins"<<support<<"/"<<int(obs.size())
            <<"supporting seams"<<report.esdSeams<<"/"<<N-1;
    if (support<3 || support*2<=int(obs.size()) || report.esdSeams*2<=N-1) {
        qWarning()<<"[ESD] insufficient cross-seam support, keeping amplitude solution";
        return true;
    }
    for (auto& br : ctx.burstResults) {
        br.aziPoly.coeffs[0]+=shift;
        br.esdShift=shift;
    }
    for (size_t i=0; i<obs.size(); ++i)
        ctx.esdResidualPhases.append(std::remainder((obs[i].shift-shift)*scales[i],2*M_PI));
    ctx.esdApplied=true;
    qDebug() << "[ESD] global azimuth shift (px)" << shift << "support" << support;
    return true;
}
