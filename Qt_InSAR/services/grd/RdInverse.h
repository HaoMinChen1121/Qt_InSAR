#pragma once
#include "RdGeometry.h"
namespace grdrd {
inline tops::Vec ecef(double lon,double lat,double h){
    constexpr double rad=0.017453292519943295, f=1./298.257223563,e2=f*(2-f);
    double s=std::sin(lat*rad),n=6378137/std::sqrt(1-e2*s*s),r=(n+h)*std::cos(lat*rad);
    return {r*std::cos(lon*rad),r*std::sin(lon*rad),(n*(1-e2)+h)*s};
}
struct RadarPoint {double col=0,line=0,t=0,range=0;};
enum class Result {Valid,OutsideZone,MissingHeight,OutsideRadar,NonConvergent,InvalidPower,OutsideCrop,InvalidFacet,Count};
inline Result inverse(const Geometry& g,tops::Vec p,RadarPoint& out,double seed=-1){
    double t=seed>=0&&seed<=g.duration?seed:g.duration*.5;
    for(int i=0;i<12;++i){
        if(t<g.orbit.front().t||t>g.orbit.back().t)return Result::OutsideRadar;
        auto s=g.state(t);
        auto los=p-s.pos;
        double delta=los.dot(s.vel)/s.vel.dot(s.vel);
        if(!std::isfinite(delta))return Result::NonConvergent;
        if(std::abs(delta)<1e-8){
            if(t<-.1||t>g.duration+.1)return Result::OutsideRadar;
            out.range=los.norm();out.t=t;
            out.col=g.ground(std::clamp(t,0.,g.duration),out.range)/g.spacing;
            out.line=t/g.dt;
            return Result::Valid;
        }
        t+=delta;
    }
    return Result::NonConvergent;
}
// Validate against the annotated ellipsoid heights, independently of the selected DEM.
inline QJsonObject residuals(const Geometry& g,bool annotationOnly=false,bool legacy=false){
    double lc=0,cc=0,lmax=0,cmax=0,tmax=0;
    int n=0;
    for(auto p:g.points){
        RadarPoint a;
        require(inverse(g,ecef(p.lon,p.lat,p.height),a)==Result::Valid,"注释定位点反算失败");
        // XML diagnostic only. Never apply discrete record switches to the image.
        if(annotationOnly)a.col=g.nearestRecord(p.t).eval(a.range,false)/g.spacing;
        if(legacy)a.col=g.distance(std::clamp(a.t,0.,g.duration),a.range,false)/g.spacing;
        double dl=a.line-p.line,dc=a.col-p.col;
        lc+=dl*dl;cc+=dc*dc;++n;
        lmax=std::max(lmax,std::abs(dl));cmax=std::max(cmax,std::abs(dc));
        tmax=std::max(tmax,std::abs(a.t-p.t));
    }
    require(n>0,"缺少反算检查点");
    return {{"count",n},{"lineRMSE",std::sqrt(lc/n)},{"columnRMSE",std::sqrt(cc/n)},
        {"maxLine",lmax},{"maxColumn",cmax},{"maxTimeDifferenceUs",tmax*1e6},
        {"withinOnePixel",lmax<=1&&cmax<=1}};
}
}
