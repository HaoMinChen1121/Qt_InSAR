#include "services/Registration/steps/EsdCorrector.h"
#include "services/Registration/PipelineContext.h"
#include "io/GeoTIFF/GdalSlcReader.h"
#include "sensors/Sentinel1/SentinelDataReader.h"
#include <QDebug>
#include <QtGlobal>
#include <cmath>
#include <complex>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include "algorithms/Registration/TopsMath.h"
#include "algorithms/Registration/Correlation.h"
#include "algorithms/Registration/SincInterpolator.h"
#include "algorithms/Registration/SincInterpCore.h"
#include "algorithms/Interferometry/DerampCore.h"

#include "services/Registration/steps/EsdRefinement.h"
namespace esd {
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
    auto probe=[&](int b,int cx,int cy,double extra,bool training)->tops::Observation {
        const auto& p=ctx.burstResults[b].rangePoly.coeffs;
        const auto& q=ctx.burstResults[b].aziPoly.coeffs;
        const double t=double(cx)/W,a=double(cy)/ctx.data.masterHeight;
        const double dx=extra+p[0]+p[1]*t+p[2]*a+p[3]*a*t+p[4]*t*t+p[5]*a*a;
        const double dy=q[0]+q[1]*a+q[2]*t;
        if (!std::isfinite(dx) || !std::isfinite(dy)) return {};
        const int mx=cx-n/2,my=cy-n/2;
        const int sx=mx+int(std::floor(dx))-k;
        const int sy=ctx.slaveRowFor(my)+int(std::floor(dy))-k;
        const int base=ctx.slaveRowFor(b*L);
        if (sx<0 || sx+side>sw || sy<base || sy+side>base+L) return {};
        for (int r=0;r<n;++r) {
            const int line=my-b*L+r;
            if (!tops::valid(ctx.mask(b,false),line,mx) ||
                !tops::valid(ctx.mask(b,false),line,mx+n-1) ||
                !tops::valid(ctx.mask(b,true),sy-base+k+r,sx+k) ||
                !tops::valid(ctx.mask(b,true),sy-base+k+r,sx+k+n-1)) return {};
        }
        Window m(n*n),s(side*side),tmp(n*side),aligned(n*n);
        if (ctx.useBurstCache) {
            if (!ctx.masterSdr->readWindow(mx,my,n,n,m.data()) ||
                !ctx.slaveSdr->readWindow(sx,sy,side,side,s.data())) return {};
        } else {
            m=ctx.masterReader->readBandWindow(0,mx,my,n,n);
            s=ctx.slaveReader->readBandWindow(0,sx,sy,side,side);
            if (m.size()!=n*n || s.size()!=side*side) return {};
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
        if (pk.weight<=0 || std::abs(pk.shift)>0.5 || std::abs(pk.azimuth)>0.5) return {};
        if (!training) return pk;
        ++report.dftCandidates;
        const char* reason=nullptr;
        if (refineTopsDft(m.constData(),out,n,pk.shift,pk.azimuth,&reason)) ++report.dftAccepted;
        else {
            const auto key=QString::fromLatin1(reason);
            report.dftRejected[key]=report.dftRejected.value(key).toInt()+1;
        }
        return pk;
    };
    std::vector<tops::Sample> train;
    auto best=ctx.burstResults;
    double bestError=1e9;
    for (int pass=1;pass<=4;++pass) {
        std::vector<tops::Observation> rg,az;
        std::vector<tops::Sample> current;
        for (int b=0;b<N;++b) {
            std::vector<tops::Observation> localR,localA;
            for (int i=0;i<5;++i) {
                const int cx=(2*i+1)*W/10, cy=b*L+(i%2?L/3:2*L/3);
                auto pk=probe(b,cx,cy,0,true);
                if (!(pk.weight>0)) continue;
                localR.push_back({pk.shift,pk.weight});
                localA.push_back({pk.azimuth,pk.weight});
            }
            if (localR.size()<2) continue;
            rg.push_back({tops::median(localR),1});
            az.push_back({tops::median(localA),1});
            current.push_back({(b+0.5)/N,rg.back().shift});
        }
        const double dr=tops::median(rg), da=tops::median(az);
        int votes=0;
        for (size_t j=0;j<rg.size();++j)
            if (std::abs(rg[j].shift-dr)<0.1 && std::abs(az[j].shift-da)<0.1) ++votes;
        qDebug()<<"[Refine] pass"<<pass<<"residual R/A (px)"<<dr<<da<<"support"<<votes<<"/"<<N;
        if (votes*2<=N) break;
        const double error=std::max(std::abs(dr),std::abs(da));
        if (error>=bestError) break;
        train=current;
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
    // Fit only a continuous range slope. Keep the centre fixed. Test on
    // separate columns by resampling the original complex patch twice.
    auto& audit=report.esdLoop;
    audit["rangeDecision"]="NOT_ELIGIBLE";
    const auto fit=tops::robustTrend(train);
    if (!report.amplitudeConverged || W<32*n || N<5 || int(train.size())*2<=N ||
        !fit.valid || fit.span<0.6) return report.amplitudeConverged;
    audit["rangeSlopePx"]=fit.slope;
    audit["rangeMadPx"]=fit.mad;
    if (std::abs(fit.slope)>0.10 || std::abs(fit.slope)*fit.span<std::max(0.012,3.*fit.mad)) {
        audit["rangeDecision"]="WEAK_OR_UNSAFE";
        return true;
    }
    std::vector<double> before,after;
    int improved=0,lost=0;
    double baseline=0,candidate=0;
    for (int b=0;b<N;++b) {
        std::vector<double> oldValues,newValues;
        for (int percent:{23,39,56,76}) {
            const int cx=percent*W/100, cy=b*L+L/2;
            auto u=probe(b,cx,cy,0,false);
            if (!(u.weight>0)) continue;
            auto v=probe(b,cx,cy,fit.slope*(double(cy)/ctx.data.masterHeight-0.5),false);
            if (!(v.weight>0)) { ++lost; continue; }
            oldValues.push_back(u.shift); newValues.push_back(v.shift);
        }
        if (oldValues.size()<2) continue;
        const double x=std::abs(tops::midpointMedian(oldValues)),y=std::abs(tops::midpointMedian(newValues));
        baseline+=x; candidate+=y;
        before.push_back(x); after.push_back(y);
        if (y<x) ++improved;
    }
    const int votes=int(before.size());
    audit["rangeVerifiedBursts"]=votes;
    audit["rangeImproved"]=improved;
    audit["rangeLostWindows"]=lost;
    if (votes) {
        audit["rangeBeforeMaePx"]=baseline/votes;
        audit["rangeAfterMaePx"]=candidate/votes;
    }
    const bool accept=votes*2>N && !lost && improved*2>votes &&
        candidate+0.001*votes<baseline && candidate<0.9*baseline &&
        *std::max_element(after.begin(),after.end())<=*std::max_element(before.begin(),before.end())+0.003;
    if (accept) ctx.beforeRange=ctx.burstResults;
    if (accept) for (auto& br:ctx.burstResults) {
        br.rangePoly.coeffs[0]-=0.5*fit.slope;
        br.rangePoly.coeffs[2]+=fit.slope;
    }
    audit["rangeDecision"]=accept ? "APPLIED" : "RETAINED";
    qDebug()<<"[RangeTrend]"<<audit["rangeDecision"].toString()<<"slope"<<fit.slope
            <<"before/after MAE"<<(votes?baseline/votes:-1.)<<(votes?candidate/votes:-1.);
    return true;
}

}
