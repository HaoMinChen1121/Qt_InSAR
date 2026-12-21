#pragma once
#include "TopsMath.h"
#include "dataaccess/annotation/SlcAnnotation.h"
#include "algorithms/ComplexSoA.h"

namespace tops {
template<class T>
const T* nearestRecord(const QVector<T>& records, QDateTime time) {
    const T* result=nullptr;
    for (const auto& r: records)
        if (r.azimuthTime.isValid() && (!result ||
            qAbs(r.azimuthTime.msecsTo(time))<qAbs(result->azimuthTime.msecsTo(time)))) result=&r;
    return result;
}
inline double evaluatePoly(const QVector<double>& p,double t) {
    double v=0;
    for (int i=p.size()-1;i>=0;--i) v=v*t+p[i];
    return v;
}
using PhaseTable=std::vector<std::vector<CarrierColumn>>;
inline PhaseTable xmlTable(const SlcAnnotation& a,int width,int lines,int count) {
    if (width<=0 || lines<=0 || count<=0 || a.samplesPerBurst!=width || a.linesPerBurst!=lines ||
        a.burstList.size()!=count || !(a.azimuthTimeInterval>0 && a.slantRangeTime>0 &&
        a.rangeSamplingRate>0 && a.radarFrequency>0 && a.azimuthSteeringRate>0)) return {};
    PhaseTable result(count);
    for(int b=0;b<count;++b) {
        const auto& burst=a.burstList[b];
        auto mid=burst.azimuthTime.addMSecs(qRound(500*lines*a.azimuthTimeInterval));
        if(!mid.isValid()) return {};
        const auto* fm=nearestRecord(a.azimuthFmRates,mid);
        const auto* dc=nearestRecord(a.dopplerEstimates,mid);
        if(!fm || !dc || fm->polynomial.isEmpty() || !(fm->t0>0 && dc->t0>0)) return {};
        const auto& poly=dc->dataDcPoly.isEmpty() || dc->rmsErrorAboveThreshold ?
                         dc->geometryDcPoly : dc->dataDcPoly;
        if(poly.isEmpty()) return {};
        double speed=0;
        for(int j=1;j<a.orbitList.size();++j) {
            const auto &u=a.orbitList[j-1], &v=a.orbitList[j];
            if(!u.utcTime.isValid() || !v.utcTime.isValid() ||
               mid<u.utcTime || mid>v.utcTime || v.utcTime<=u.utcTime) continue;
            double f=double(u.utcTime.msecsTo(mid))/u.utcTime.msecsTo(v.utcTime);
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
        const double origin=lines*0.5*a.azimuthTimeInterval+row[first].reference;
        for(auto& c:row) c.reference=origin-c.reference;
    }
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
}
