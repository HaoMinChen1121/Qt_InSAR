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
#include "algorithms/SincInterpCore.h"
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

// A trial never changes the registration model. Reuse the same original
// samples, horizontal sinc rows and validity mask for all vertical offsets.
using Lut = QVector<QVector<float>>;
using Looks = std::vector<QVector<Complex>>;
struct OverlapPatch {
    int b, first, second, h;
    double cycle, fraction;
};

OverlapPatch overlapPatch(const PipelineContext& ctx,int b,double hz) {
    const int L=ctx.data.linesPerBurst;
    const double cycle=ctx.masterCycle(b,cycleSeconds(*ctx.masterBand,b));
    const int overlap=tops::overlap(L,cycle,hz);
    const int cap=ctx.params->esdOverlapLines;
    const int h=cap>0 ? qMin(cap,overlap) : overlap;
    const int skip=(overlap-h)/2;
    return {b,L-overlap+skip,skip,h,cycle,cycle*hz-std::round(cycle*hz)};
}

bool interferograms(PipelineContext& ctx,int b,int top,int h,tops::SeamWindow window,
                    double hz,double kt,const Lut& lut,const std::vector<double>& offsets,
                    Looks& out,const tops::PhaseTable* alternative=nullptr) {
    const int L=ctx.data.linesPerBurst, W=ctx.data.masterWidth, sw=ctx.data.slaveWidth;
    const int x=window.x,w=window.width,my=b*L+top,base=ctx.slaveRowFor(b*L);
    const int k=qMax(1,ctx.params->sincWindowSize);
    const auto& br=ctx.burstResults[b];
    const auto& p=br.rangePoly.coeffs;
    const auto& q=br.aziPoly.coeffs;
    QVector<double> u(w*h),v(w*h);
    int x0=sw,x1=-1,y0=L,y1=-1;
    for (int r=0;r<h;++r) {
        const double a=double(my+r)/ctx.data.masterHeight;
        for (int c=0;c<w;++c) {
            const double t=double(x+c)/W;
            const int i=r*w+c;
            u[i]=x+c+p[0]+p[1]*t+p[2]*a+p[3]*t*a+p[4]*t*t+p[5]*a*a;
            v[i]=top+r+q[0]+q[1]*a+q[2]*t;
            if (!(u[i]>-sw && u[i]<2*sw && v[i]>-L && v[i]<2*L)) return false;
            const int ix=int(std::floor(u[i])),iy=int(std::floor(v[i]));
            x0=qMin(x0,ix-k); x1=qMax(x1,ix+k);
            y0=qMin(y0,iy-k-1); y1=qMax(y1,iy+k+1);
        }
    }
    x0=qMax(0,x0); x1=qMin(sw-1,x1);
    y0=qMax(0,y0); y1=qMin(L-1,y1);
    const int nx=x1-x0+1,ny=y1-y0+1;
    if (nx<=0 || ny<=0 || nx>w+2*k+64 || ny>h+2*k+64) return false;
    Window m(w*h),s(nx*ny);
    if (ctx.useBurstCache) {
        if (!ctx.masterSdr->readWindow(x,my,w,h,m.data()) ||
            !ctx.slaveSdr->readWindow(x0,base+y0,nx,ny,s.data())) return false;
    } else {
        m=ctx.masterReader->readBandWindow(0,x,my,w,h);
        s=ctx.slaveReader->readBandWindow(0,x0,base+y0,nx,ny);
        if (m.size()!=w*h || s.size()!=nx*ny) return false;
    }
    const auto& band=*ctx.slaveBand;
    tops::BurstCarrier carrier{sw,L,hz,kt,band.nearRange,band.rangeSpacing,band.azimuthFmRate};
    ctx.attachPhase(carrier,base/L);
    // Cache is already deramped. Change basis on the private patch only.
    const auto original=carrier;
    if (alternative) {
        if (base/L>=int(alternative->size()) || int((*alternative)[base/L].size())!=sw) return false;
        carrier.columns=(*alternative)[base/L].data();
    }
    if (!ctx.useBurstCache || alternative)
        for (int r=0;r<ny;++r) for (int c=0;c<nx;++c) {
            double phase=carrier.phase(x0+c,y0+r);
            if (ctx.useBurstCache) phase-=original.phase(x0+c,y0+r);
            s[r*nx+c]*=std::complex<float>(std::polar(1.,phase));
        }

    sar::ComplexSoA src,horizontal;
    src.fromAos(s.constData(),nx*ny);
    out.assign(offsets.size(),QVector<Complex>(w*h));
    // QVector is implicitly shared. Detach once per look.
    std::vector<Complex*> dest;
    for (auto& im:out) dest.push_back(im.data());
    QVector<double> sx(w),sy(w);
    Window z(w);
    const auto* mask=s.constData();
    for (int r=0;r<h;++r) {
        int lo=ny,hi=-1;
        for (int c=0;c<w;++c) {
            const int i=r*w+c;
            sx[c]=u[i]-x0;
            const int iy=int(std::floor(v[i]))-y0;
            lo=qMin(lo,iy-k-1); hi=qMax(hi,iy+k+1);
        }
        lo=qMax(0,lo); hi=qMin(ny-1,hi);
        if (hi<lo) continue;
        const int rows=hi-lo+1;
        sar::sincInterp1D_Horizontal_SoA(src.view(lo*nx,rows*nx),nx,rows,sx,lut,k,horizontal,w);
        for (size_t j=0;j<offsets.size();++j) {
            for (int c=0;c<w;++c) sy[c]=v[r*w+c]+offsets[j]-y0-lo;
            sar::sincInterp1D_Vertical_SoA(horizontal.view(0,rows*w),rows,w,sy,lut,k,z.data());
            for (int c=0;c<w;++c) {
                const int i=r*w+c;
                const double yy=v[i]+offsets[j];
                if (u[i]<0 || u[i]>sw-1 || yy<0 || yy>L-1) continue;
                // Reject zero-filled samples even when sinc sidelobes leak in.
                const int ix=qRound(u[i])-x0,iy=qRound(yy)-y0;
                if (ix<0 || ix>=nx || iy<0 || iy>=ny || !(std::norm(mask[iy*nx+ix])>0)) continue;
                dest[j][i]=Complex(m[i])*std::conj(Complex(carrier.restore(z[c],u[i],yy)));
            }
        }
    }
    return true;
}

struct Measurement {
    Complex sum{};
    double aa=0,dd=0;
    double coherence() const { return aa>0 && dd>0 ? std::abs(sum)/std::sqrt(aa*dd) : 0; }
    double phase() const { return std::arg(sum); }
};

// Paired observations on the intersection of valid pixels, without selecting
// bins on the candidate's coherence. Trials cannot drop difficult locations.
bool measure(PipelineContext& ctx,const OverlapPatch& patch,tops::SeamWindow win,
             double hz,double kt,const Lut& lut,const std::vector<double>& offsets,
             std::vector<Measurement>& result,bool compare=false) {
    Looks a,d;
    if (!interferograms(ctx,patch.b-1,patch.first,patch.h,win,hz,kt,lut,offsets,a) ||
        !interferograms(ctx,patch.b,patch.second,patch.h,win,hz,kt,lut,offsets,d)) return false;
    if (compare) {
        for (const auto* table:{&ctx.localPhase,&ctx.indexPhase,&ctx.scenePhase}) {
            if (table->empty()) continue;
            Looks u,v;
            if (!interferograms(ctx,patch.b-1,patch.first,patch.h,win,hz,kt,lut,{0},u,table) ||
                !interferograms(ctx,patch.b,patch.second,patch.h,win,hz,kt,lut,{0},v,table)) return false;
            a.push_back(std::move(u.front())); d.push_back(std::move(v.front()));
        }
    }
    result.assign(a.size(),Measurement{});
    std::vector<Complex> u(a.size());
    int count=0,available=0;
    for (int i=0;i<win.width*patch.h;++i) {
        bool valid=true;
        for (size_t j=0;j<a.size();++j) {
            u[j]=tops::aligned(a[j],i,win.width,patch.fraction);
            const double energy=std::norm(u[j])*std::norm(d[j][i]);
            if (!(energy>0 && std::isfinite(energy))) { valid=false; break; }
            if (!j) ++available;
        }
        if (!valid) continue;
        ++count;
        for (size_t j=0;j<a.size();++j) {
            auto& val=result[j];
            val.sum+=u[j]*std::conj(d[j][i]);
            val.aa+=std::norm(u[j]); val.dd+=std::norm(d[j][i]);
        }
    }
    return count>=128 && count*10>=9*available && result[0].coherence()>=0.3;
}

struct Trial {
    QVector<double> phases;
    std::vector<double> bySeam;
    int improved=0,weak=0;
    double rms=0,p95=0;
    void summarize() {
        double square=0;
        for (double v:bySeam) square+=v*v;
        rms=std::sqrt(square/bySeam.size());
        std::vector<double> tail;
        for (double v:phases) tail.push_back(std::abs(v));
        std::sort(tail.begin(),tail.end());
        p95=tail[size_t(std::ceil(0.95*tail.size()))-1];
    }
};
}

bool EsdCorrector::execute(PipelineContext& ctx) {
    if (!ctx.isTopsar) return true;
    const int N=ctx.data.burstCount, L=ctx.data.linesPerBurst, W=ctx.data.masterWidth;
    auto& report=ctx.qualityReport;
    auto& loop=report.esdLoop;
    loop=QJsonObject{{"appliedPx",0.0},{"decision","NOT_RUN"}};
    auto finish=[&](const char* reason) {
        loop["decision"]=QString::fromLatin1(reason);
        qDebug()<<"[ESDLoop]"<<reason<<"applied (px)"<<loop.value("appliedPx").toDouble();
        return true;
    };
    report.refinementRange=report.refinementAzimuth=0;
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
    if (!ctx.strategy || (!ctx.strategy->useFine && ctx.strategy->azimuthCorrection!=AzimuthCorrection::ESD)) return finish("DISABLED");
    if (N<2 && !ctx.strategy->useFine) return finish("NO_OVERLAP");
    const auto& band = *ctx.slaveBand;
    const int sw = ctx.data.slaveWidth;
    const double hz = ctx.data.masterAzimuthFrequency>0 ? ctx.data.masterAzimuthFrequency : ctx.params->masterPrf;
    if (!(hz>0 && std::isfinite(hz)) || qMin(W,sw)<64 || L<=0 || L!=band.linesPerBurst ||
        (!ctx.xmlPhase.empty() && !(ctx.xmlHz>0 && std::isfinite(ctx.xmlHz))) ||
        (ctx.useBurstCache && qEnvironmentVariableIntValue("INSAR_SLAVE_PROFILE")==1)) {
        qWarning() << "[ESD] incompatible timing, grid or phase profile, retaining geometry";
        return finish("INCOMPATIBLE_GRID");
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
        return finish("MISSING_CARRIER");
    }
    if (ctx.strategy->useFine && !refineOffsets(ctx,hz,kt)) {
        qWarning()<<"[Refine] no convergence within 0.02 px; retaining best grid, ESD skipped";
        return finish("AMPLITUDE_NOT_CONVERGED");
    }
    if (N<2) return finish("NO_OVERLAP");
    if (ctx.strategy->azimuthCorrection!=AzimuthCorrection::ESD) return finish("DISABLED");
    const int common=qMin(W,sw), bins=qMin(16,common/64);
    // The fitted shift and the sampling polynomial are in slave lines.
    const double slaveHz=ctx.xmlPhase.empty() ? hz : ctx.xmlHz;
    Lut lut;
    initSincLUT(qMax(1,ctx.params->sincWindowSize),ctx.params->sincBeta,lut);
    // Fixed geometry before ESD. Keep validation and final holdouts untouched.
    if (!ctx.xmlPhase.empty() && !ctx.localPhase.empty()) {
        QJsonArray models{"common","local"};
        if (!ctx.indexPhase.empty()) models.append("index");
        if (!ctx.scenePhase.empty()) models.append("sceneSpeed");
        QJsonArray audit;
        for (int b=1;b<N;++b) {
            const auto patch=overlapPatch(ctx,b,hz);
            if (patch.h<4) continue;
            for (int bin=0;bin<bins;bin+=qMax(1,bins/4)) {
                if (mCancelled) return false;
                auto win=tops::seamWindow(common,bins,bin,tops::SeamZone::Estimate);
                const int width=qMin(96,win.width);
                win.x+=(win.width-width)/2; win.width=width;
                std::vector<Measurement> data;
                if (!measure(ctx,patch,win,hz,kt,lut,{0},data,true)) continue;
                QJsonArray phase,coherence;
                for (auto& m:data) {
                    phase.append(m.phase()); coherence.append(m.coherence());
                }
                audit.append(QJsonObject{{"seam",b},{"x",win.x},{"width",width},
                                         {"phaseRad",phase},{"coherence",coherence}});
            }
        }
        loop["phaseModels"]=models;
        loop["beforeEsdComparison"]=audit;
        qDebug()<<"[PhaseTrial] pre-ESD models"<<models<<"paired windows"<<audit.size();
    }
    std::vector<int> seams;
    std::vector<tops::Observation> obs;
    std::vector<double> scales;
    for (int b=1; b<N; ++b) {
        if (mCancelled) return false;
        const auto patch=overlapPatch(ctx,b,hz);
        const double cycle=patch.cycle, fraction=patch.fraction;
        const int h=patch.h, skip=patch.second, overlap=L-patch.first+skip;
        if (h<4) continue;
        for (int bin=0; bin<bins; ++bin) {
            if (mCancelled) return false;
            const auto win=tops::seamWindow(common,bins,bin,tops::SeamZone::Estimate);
            const int x=win.x,w=win.width;
            std::vector<Measurement> measured;
            if (!measure(ctx,patch,win,hz,kt,lut,{0},measured)) continue;
            const Complex sum=measured[0].sum;
            const double coherence=measured[0].coherence();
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
            const double shift=tops::azShift(std::arg(sum),df,slaveHz);
            if (!std::isfinite(shift) || std::abs(shift)>0.5) continue;
            seams.push_back(b);
            obs.push_back({shift,coherence*coherence});
            scales.push_back(2*M_PI*df/slaveHz);
        }
        qDebug() << "[ESD] seam" << b << "overlap lines" << overlap << "used" << h << "fractional line" << fraction;
    }
    // Each seam casts one vote, regardless of how many bright bins it contains.
    std::vector<tops::Observation> seamVotes;
    for (int b=1;b<N;++b) {
        std::vector<tops::Observation> local;
        for (size_t i=0;i<obs.size();++i) if (seams[i]==b) local.push_back(obs[i]);
        if (local.size()>=2) seamVotes.push_back({tops::median(local),1});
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
    report.esdBins=int(obs.size());
    report.esdSupport=support;
    report.esdSeams=0;
    QJsonArray votes;
    for (int b=1;b<N;++b) {
        const bool supports=hits[b]>=2 && hits[b]*2>total[b];
        if (supports) ++report.esdSeams;
        votes.append(QJsonObject{{"seam",b},{"support",hits[b]},{"valid",total[b]},{"supports",supports}});
    }
    loop["estimationSeams"]=votes;
    qDebug()<<"[ESD] supporting bins"<<support<<"/"<<int(obs.size())
            <<"supporting seams"<<report.esdSeams<<"/"<<N-1;
    if (!seamVotes.empty()) loop["candidatePx"]=shift;
    if (support<3 || support*2<=int(obs.size()) || report.esdSeams*2<=N-1)
        return finish("INSUFFICIENT_SUPPORT");
    if (std::abs(shift)<1e-6) return finish("NO_CHANGE");

    // Closed loop on the right quarter. Full and damped updates are both
    // evaluated directly from the original complex slave, never cascaded.
    const std::vector<double> offsets{0,shift,shift*0.5};
    std::vector<Trial> trials(offsets.size());
    QJsonArray paired;
    for (int b=1;b<N;++b) {
        const auto patch=overlapPatch(ctx,b,hz);
        if (patch.h<4) continue;
        std::vector<std::vector<double>> local(offsets.size());
        std::vector<int> weak(offsets.size());
        for (int bin=0;bin<bins;++bin) {
            if (mCancelled) return false;
            const auto win=tops::seamWindow(common,bins,bin,tops::SeamZone::Trial);
            std::vector<Measurement> measured;
            if (!measure(ctx,patch,win,hz,kt,lut,offsets,measured)) continue;
            for (size_t j=0;j<offsets.size();++j) {
                local[j].push_back(measured[j].phase());
                if (!(measured[j].coherence()>=0.3)) ++weak[j];
            }
        }
        QJsonObject row{{"seam",b},{"bins",int(local[0].size())}};
        if (local[0].size()>=2) {
            QJsonArray medians;
            for (size_t j=0;j<offsets.size();++j) {
                auto& trial=trials[j];
                trial.weak+=weak[j];
                for (double& v:local[j]) { trial.phases.append(v); v=std::abs(v); }
                const double value=tops::midpointMedian(local[j]);
                trial.bySeam.push_back(value);
                if (value+1e-6<trials[0].bySeam.back()) ++trial.improved;
                medians.append(value);
            }
            row["medianAbsRad"]=medians;
        }
        paired.append(row);
    }
    const auto& before=trials[0];
    const int count=int(before.bySeam.size());
    loop["seams"]=paired;
    loop["pairedBins"]=int(before.phases.size());
    loop["pairedSeams"]=count;
    if (count*2<=N-1 || before.phases.size()<3) return finish("INSUFFICIENT_VALIDATION");
    size_t selected=0;
    QJsonArray scores;
    for (size_t j=0;j<trials.size();++j) {
        auto& t=trials[j];
        t.summarize();
        const bool better=j && t.improved*2>count && t.weak*10<=before.phases.size()
            && t.rms+std::max(0.001,0.01*before.rms)<before.rms && t.p95<=before.p95+0.03;
        if (better && t.rms<trials[selected].rms) selected=j;
        scores.append(QJsonObject{{"shiftPx",offsets[j]},{"seamRmsRad",t.rms},
            {"absP95Rad",t.p95},{"improvedSeams",t.improved},{"weakBins",t.weak},{"eligible",better}});
        qDebug()<<"[ESDLoop] trial (px)"<<offsets[j]<<"seam RMS / abs P95 (rad)"<<t.rms<<t.p95
                <<"improved"<<t.improved<<"/"<<count<<"weak bins"<<t.weak;
    }
    loop["trials"]=scores;
    loop["selected"]=int(selected);
    if (!selected) return finish("REJECTED_NO_GAIN");
    if (mCancelled) return false;
    for (auto& br:ctx.burstResults) {
        br.aziPoly.coeffs[0]+=offsets[selected];
        br.esdShift=offsets[selected];
    }
    ctx.esdResidualPhases=trials[selected].phases;
    ctx.esdApplied=true;
    loop["appliedPx"]=offsets[selected];
    return finish(selected==1 ? "ACCEPTED_FULL" : "ACCEPTED_HALF");
}
