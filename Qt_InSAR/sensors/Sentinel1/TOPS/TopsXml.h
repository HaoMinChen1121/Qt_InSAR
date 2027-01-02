#pragma once
#include "algorithms/Registration/TopsMath.h"
#include "io/SAFE/SlcAnnotation.h"
#include "core/Utilities/ComplexSoA.h"

#include <QJsonArray>
#include <QJsonObject>

namespace tops {
inline qint64 utcUs(const QDateTime& t,int us) {
    return t.toMSecsSinceEpoch()*1000+std::max(0,us);
}
template<class T> qint64 annotationUs(const T& record) {
    return utcUs(record.azimuthTime,record.subMsUs);
}
template<class T>
const T* nearestRecord(const QVector<T>& records, qint64 time) {
    const T* result=nullptr;
    for (const auto& r: records)
        if (r.azimuthTime.isValid() && (!result ||
            qAbs(annotationUs(r)-time)<qAbs(annotationUs(*result)-time))) result=&r;
    return result;
}
inline double evaluatePoly(const QVector<double>& p,double t) {
    double v=0;
    for (int i=p.size()-1;i>=0;--i) v=v*t+p[i];
    return v;
}
using PhaseTable=std::vector<std::vector<CarrierColumn>>;
// Alternatives are internal diagnostic controls. Only Common feeds the output.
enum class PhaseMode { Common, Local, Index, SceneSpeed };
inline PhaseTable xmlTable(const SlcAnnotation& a,int width,int lines,int count,
                           PhaseMode mode=PhaseMode::Common,QJsonArray* audit=nullptr) {
    if (audit) *audit=QJsonArray{};
    if (width<=0 || lines<=0 || count<=0 || a.samplesPerBurst!=width || a.linesPerBurst!=lines ||
        a.burstList.size()!=count || !(a.azimuthTimeInterval>0 && a.slantRangeTime>0 &&
        a.rangeSamplingRate>0 && a.radarFrequency>0 && a.azimuthSteeringRate>0)) return {};
    int common=0,last=width-1;
    for (const auto& burst:a.burstList) {
        if (!burst.azimuthTime.isValid()) return {};
        for (int x:burst.firstValidSample) if (x>=0) common=std::max(common,x);
        for (int x:burst.lastValidSample) if (x>=0) last=std::min(last,x);
    }
    if (common>last) return {};
    const qint64 half=qRound64(500000.*lines*a.azimuthTimeInterval);
    const qint64 scene=(annotationUs(a.burstList.first())+annotationUs(a.burstList.last()))/2+half;
    QJsonArray details;
    PhaseTable result(count);
    for(int b=0;b<count;++b) {
        const auto& burst=a.burstList[b];
        const qint64 mid=annotationUs(burst)+half;
        const qint64 velocityTime=mode==PhaseMode::SceneSpeed ? scene : mid;
        const auto* fm=nearestRecord(a.azimuthFmRates,mid);
        const auto* dc=nearestRecord(a.dopplerEstimates,mid);
        if (mode==PhaseMode::Index) {
            if (b>=a.azimuthFmRates.size() || b>=a.dopplerEstimates.size()) return {};
            fm=&a.azimuthFmRates[b]; dc=&a.dopplerEstimates[b];
        }
        if(!fm || !dc || fm->polynomial.isEmpty() || !(fm->t0>0 && dc->t0>0)) return {};
        const auto& poly=dc->dataDcPoly.isEmpty() || dc->rmsErrorAboveThreshold ?
                         dc->geometryDcPoly : dc->dataDcPoly;
        if(poly.isEmpty()) return {};
        double speed=0;
        for(int j=1;j<a.orbitList.size();++j) {
            const auto &u=a.orbitList[j-1], &v=a.orbitList[j];
            if(!u.utcTime.isValid() || !v.utcTime.isValid()) continue;
            const auto t0=utcUs(u.utcTime,u.subMsUs), t1=utcUs(v.utcTime,v.subMsUs);
            if (velocityTime<t0 || velocityTime>t1 || t1<=t0) continue;
            const double f=double(velocityTime-t0)/(t1-t0);
            speed=std::hypot(u.velX+f*(v.velX-u.velX),u.velY+f*(v.velY-u.velY),u.velZ+f*(v.velZ-u.velZ));
            break;
        }
        if(!(speed>6000 && speed<9000)) return {};
        const double rot=2*speed*a.azimuthSteeringRate*3.141592653589793/180*a.radarFrequency/299792458.;
        auto& row=result[b];
        int first=0;
        for(int x:burst.firstValidSample) first=std::max(first,x);
        if(first>=width) return {};
        for(int x=0;x<width;++x) {
            const double tau=a.slantRangeTime+x/a.rangeSamplingRate;
            const double ka=evaluatePoly(fm->polynomial,tau-fm->t0);
            const double fd=evaluatePoly(poly,tau-dc->t0);
            const double kt=ka*rot/(ka-rot);
            if(!(ka<0 && kt>0 && std::isfinite(kt) && std::isfinite(fd/ka))) return {};
            row.push_back({kt,fd,fd/ka});
        }
        const int ref=mode==PhaseMode::Local ? first : common;
        const double origin=lines*0.5*a.azimuthTimeInterval+row[ref].reference;
        for(auto& c:row) c.reference=origin-c.reference;
        if (audit) {
            QJsonArray samples;
            for (int x:{common,(common+last)/2,last}) {
                const auto& c=row[x];
                const double ka=evaluatePoly(fm->polynomial,a.slantRangeTime+x/a.rangeSamplingRate-fm->t0);
                samples.append(QJsonObject{{"x",x},{"ka",ka},{"kt",c.kt},{"dcHz",c.dc},{"refSec",c.reference}});
            }
            int y0=-1,y1=-1;
            for(int y=0;y<qMin(burst.firstValidSample.size(),burst.lastValidSample.size());++y)
                if(burst.firstValidSample[y]>=0 && burst.lastValidSample[y]>=burst.firstValidSample[y]) {
                    if(y0<0) y0=y;
                    y1=y;
                }
            // Strings preserve integer UTC microseconds through JSON consumers.
            const auto stamp=[](qint64 us){return QString::number(us);};
            QJsonObject timing{{"startUs",stamp(annotationUs(burst))},{"carrierCentreUs",stamp(mid)},
                {"hasMicroseconds",burst.subMsUs>=0},{"lineSec",a.azimuthTimeInterval},
                {"firstValidLine",y0},{"lastValidLine",y1},{"anxSec",burst.azimuthAnxTime},
                {"fmUs",stamp(annotationUs(*fm))},{"dcUs",stamp(annotationUs(*dc))},
                {"fmT0Sec",fm->t0},{"dcT0Sec",dc->t0}};
            if(burst.sensingTime.isValid() && burst.sensingSubMsUs>=0)
                timing["sensingUs"]=stamp(utcUs(burst.sensingTime,burst.sensingSubMsUs));
            if(b>0 && burst.subMsUs>=0 && a.burstList[b-1].subMsUs>=0) {
                const auto& prev=a.burstList[b-1];
                const double cycle=(annotationUs(burst)-annotationUs(prev))*1e-6;
                timing["utcCyclePx"]=cycle/a.azimuthTimeInterval;
                if(burst.azimuthAnxTime>prev.azimuthAnxTime && prev.azimuthAnxTime>0)
                    timing["utcMinusAnxCyclePx"]=(cycle-(burst.azimuthAnxTime-prev.azimuthAnxTime))/a.azimuthTimeInterval;
            }
            details.append(QJsonObject{{"timing",timing},{"burst",b+1},{"first",first},{"referenceColumn",ref},
                {"fm",int(fm-a.azimuthFmRates.constData())+1},{"dc",int(dc-a.dopplerEstimates.constData())+1},
                {"fmDeltaSec",(annotationUs(*fm)-mid)*1e-6},{"dcDeltaSec",(annotationUs(*dc)-mid)*1e-6},
                {"geometryDc",dc->dataDcPoly.isEmpty() || dc->rmsErrorAboveThreshold},
                {"speedMps",speed},{"ks",rot},{"samples",samples}});
        }
    }
    if (audit) *audit=details;
    return result;
}
inline void rotateXml(sar::ComplexSoAView view,const BurstCarrier& model) {
    for(int y=0;y<model.lines;++y) for(int x=0;x<model.width;++x) {
        int i=y*model.width+x;
        auto z=std::complex<float>(view.re[i],view.im[i])*
            std::complex<float>(std::polar(1.,model.phase(x,y)));
        view.re[i]=z.real(); view.im[i]=z.imag();
    }
}
// Capture a grid before in-place deramp, then test the actual inverse
// rotation at the same integer coordinates. Skip zero-filled margins.
inline QJsonObject rotateChecked(sar::ComplexSoAView view,const BurstCarrier& model,int burst) {
    struct Probe { int index; std::complex<float> raw; };
    std::vector<Probe> probes;
    for (int y=0;y<model.lines;y+=std::max(1,model.lines/32))
        for (int x=0;x<model.width;x+=std::max(1,model.width/32)) {
            const int i=y*model.width+x;
            const std::complex<float> z(view.re[i],view.im[i]);
            if (std::norm(z)>0) probes.push_back({i,z});
        }
    rotateXml(view,model);
    double error=0;
    for (const auto& p:probes) {
        const int i=p.index;
        auto restored=model.restore({view.re[i],view.im[i]},i%model.width,i/model.width);
        error=std::max(error,double(std::abs(restored-p.raw)/std::abs(p.raw)));
    }
    QJsonObject row{{"slaveBurst",burst+1},{"samples",int(probes.size())}};
    if (!probes.empty()) row["maxRelativeError"]=error;
    return row;
}

}
