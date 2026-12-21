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
#include "algorithms/DerampCore.h"

namespace {
using Complex = std::complex<double>;
using Window = QVector<std::complex<float>>;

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
    const auto phase = [&](double col, double row) {
        // Match DerampCore's 16-column rate blocks.
        const int start = int(col)/16*16;
        const double center = start + qMin(16, sw-start)*0.5;
        const double rate = tops::rate(center,sw,band.nearRange,band.rangeSpacing,
                                       kt,band.azimuthFmRate);
        const double t = (row - L*0.5)/hz;
        return M_PI*rate*t*t;
    };
    if (!ctx.useBurstCache) {
        for (int r=0; r<h; ++r) for (int c=0; c<w; ++c)
            s[r*w+c] *= std::polar(1.f, float(phase(x+c,top+r)));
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
            z *= std::polar(1.0,-phase(x+u,top+v));
            out[r*w+c] = Complex(m[r*w+c])*std::conj(z);
        }
    }
    return true;
}
}

bool EsdCorrector::execute(PipelineContext& ctx) {
    if (!ctx.isTopsar) return true;
    const int N=ctx.data.burstCount, L=ctx.data.linesPerBurst, W=ctx.data.masterWidth;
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
    if (N<2 || !ctx.strategy || ctx.strategy->azimuthCorrection!=AzimuthCorrection::ESD) return true;
    const auto& band = *ctx.slaveBand;
    const int sw = ctx.data.slaveWidth;
    const double hz = ctx.data.masterAzimuthFrequency>0 ? ctx.data.masterAzimuthFrequency : ctx.params->masterPrf;
    if (!(hz>0) || qMin(W,sw)<64 || L!=band.linesPerBurst ||
        (ctx.useBurstCache && qEnvironmentVariableIntValue("INSAR_SLAVE_PROFILE")==1)) {
        qWarning() << "[ESD] incompatible timing, grid or phase profile, retaining geometry";
        return true;
    }
    double kt = ctx.derampRate;
    if (!ctx.useBurstCache) {
        const int width = qMin(sw,512);
        const auto data = ctx.slaveReader->readBandWindow(0,(sw-width)/2,ctx.slaveRowFor((N/2)*L),width,L);
        double confidence=0;
        if (data.size()==width*L) {
            const double estimate = sar::measureAzimuthFmRateAos(data.constData(),width,L,hz,L*0.5,&confidence);
            kt = confidence>0.2 ? estimate : band.azimuthFmRate;
        }
    }
    if (!std::isfinite(kt) || std::abs(kt)<1e-6) {
        qWarning() << "[ESD] missing deramp rate";
        return true;
    }
    std::vector<tops::Observation> obs;
    std::vector<double> scales;
    for (int b=1; b<N; ++b) {
        if (mCancelled) return false;
        const double cycle = cycleSeconds(*ctx.masterBand,b);
        const int overlap = tops::overlap(L,cycle,hz);
        const int cap=ctx.params->esdOverlapLines;
        const int h=cap>0 ? qMin(cap,overlap) : overlap;
        if (h<4) continue;
        const int skip=(overlap-h)/2;
        const int common=qMin(W,sw);
        const int bins=qMin(16,common/64);
        for (int bin=0; bin<bins; ++bin) {
            const int w=qMin(512,common/bins);
            const int x=(2*bin+1)*common/(2*bins)-w/2;
            QVector<Complex> a,d;
            if (!interferogram(ctx,b-1,L-overlap+skip,h,x,w,hz,kt,a) ||
                !interferogram(ctx,b,skip,h,x,w,hz,kt,d)) continue;
            Complex sum{};
            double aa=0, dd=0;
            int count=0;
            for (int k=0; k<a.size(); ++k) {
                if (!std::norm(a[k]) || !std::norm(d[k])) continue;
                sum += a[k]*std::conj(d[k]);
                aa += std::norm(a[k]); dd += std::norm(d[k]); ++count;
            }
            if (count<128 || !(aa>0 && dd>0)) continue;
            const double coherence=std::abs(sum)/std::sqrt(aa*dd);
            if (!(coherence>=0.3)) continue;
            // Raw chirp convention in DerampCore is exp(-i*pi*kt*t^2).
            const double df=ctx.params->deltaFdoppler!=0 ? ctx.params->deltaFdoppler :
                -tops::rate(x+w*0.5,sw,band.nearRange,band.rangeSpacing,kt,band.azimuthFmRate)*cycle;
            if (!std::isfinite(df) || std::abs(df)<1e-6) continue;
            const double shift=tops::azShift(std::arg(sum),df,hz);
            if (!std::isfinite(shift) || std::abs(shift)>0.5) continue;
            obs.push_back({shift,coherence*coherence});
            scales.push_back(2*M_PI*df/hz);
        }
        qDebug() << "[ESD] seam" << b << "overlap lines" << overlap << "used" << h;
    }
    const double shift=tops::median(obs);
    int support=0;
    for (size_t i=0; i<obs.size(); ++i)
        if (std::abs((obs[i].shift-shift)*scales[i])<0.6) ++support;
    if (support<3 || support*2<=int(obs.size())) {
        qWarning() << "[ESD] no reliable consensus, retaining geometry" << support << "/" << obs.size();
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
