#pragma once
#include "services/grd/RdInverse.h"
namespace grdrd {
// Local one-to-one facet approximation. Does not integrate overlapping facets.
inline bool projectedFactor(tops::Vec normal,tops::Vec up,tops::Vec look,tops::Vec velocity,double& factor){
    auto plane=velocity.cross(look);
    if(!(plane.norm()>0&&normal.norm()>0&&look.norm()>0))return false;
    plane=plane*(1./plane.norm());
    if(plane.dot(up)<0)plane=plane*(-1.);
    double beta=normal.dot(plane)/normal.norm();
    double gamma=normal.dot(look)/(normal.norm()*look.norm());
    if(!(gamma>.05&&beta>.05))return false;
    factor=beta/gamma;
    return std::isfinite(factor);
}
// Quality bits are non-exclusive. 255 is outside the evaluated footprint.
enum RtcFlag : unsigned { Shadow=1, Layover=2, Incomplete=4, Grazing=8 };
struct RtcPixel {
    double factor=0;
    float local=-9999,projected=-9999;
    unsigned flags=0;
    bool localReverse=false;
};
inline double degrees(double cosine){
    return std::acos(std::clamp(cosine,-1.,1.))*57.29577951308232;
}
// Elevation sections are expressed in the local tangent frame. Positive
// distance goes toward the satellite. Slant-order reversal marks overlap.
inline unsigned profileFlag(double distance,double rise,double horizontal,double vertical,double range){
    if(distance>0&&rise*horizontal>=distance*vertical)return Shadow;
    double delta=distance*distance+rise*rise-2*range*(horizontal*distance+vertical*rise);
    return distance*delta>=0?unsigned(Layover):0u;
}
template<class Sample>
inline RtcPixel integrateRtc(tops::Vec east,tops::Vec north,tops::Vec up,tops::Vec los,
                             tops::Vec velocity,double step,Sample sample,bool trace=true){
    RtcPixel r;
    double range=los.norm();
    auto axis=velocity.cross(los);
    if(!(range>0&&axis.norm()>0&&step>0)){r.flags=Grazing;return r;}
    auto look=los*(1/range);
    axis=axis*(1/axis.norm());
    if(axis.dot(up)<0)axis=axis*(-1.);
    double vertical=look.dot(up);
    auto toward=look-up*vertical;
    double horizontal=toward.norm();
    if(!(horizontal>1e-6&&vertical>0)){r.flags=Grazing;return r;}
    toward=toward*(1/horizontal);
    // Counter-clockwise corners. Split coarser cells into subcells <=30 m.
    int n=std::max(1,int(std::ceil(step/30.)));
    double d=step/n,beta=0,gamma=0;
    tops::Vec area{0,0,0};
    auto triangle=[&](tops::Vec a,tops::Vec b,tops::Vec c){
        auto v=(b-a).cross(c-a)*.5;
        double g=v.dot(look),s=v.dot(axis);
        if(g<=0)r.flags|=Shadow;
        if(s<=0){r.flags|=Layover;r.localReverse=true;}
        if(std::min(std::abs(s),std::abs(g))<.05*v.norm())r.flags|=Grazing;
        beta+=s;gamma+=g;area=area+v;
    };
    for(int j=0;j<n;++j)for(int i=0;i<n;++i){
        double x=i*d-step*.5,y=j*d-step*.5;
        tops::Vec a,b,c,e,m;
        if(!sample(x,y,a)||!sample(x+d,y,b)||!sample(x+d,y+d,c)||!sample(x,y+d,e)||
           !sample(x+d*.5,y+d*.5,m)){r.flags=Incomplete;return r;}
        triangle(a,b,m);triangle(b,c,m);triangle(c,e,m);triangle(e,a,m);
    }
    double projected=std::hypot(gamma,beta);
    if(!(area.norm()>0&&projected>0)){r.flags|=Grazing;return r;}
    r.local=float(degrees(gamma/area.norm()));
    r.projected=float(degrees(gamma/projected));
    // Trace both sides of the ground range section beyond the tile/ROI.
    if(trace)for(int sign:{1,-1})for(int k=1;k<=100;++k){
        double distance=sign*30.*k;
        tops::Vec p;
        if(!sample(distance*toward.dot(east),distance*toward.dot(north),p)){
            r.flags|=Incomplete;break;
        }
        unsigned flag=profileFlag(distance,p.dot(up),horizontal,vertical,range);
        r.flags|=flag;
        if(flag)break;
    }
    if(!r.flags)r.factor=beta/gamma;
    return r;
}
inline RtcPixel rtcPixel(const TerrainGrid& dem,double lon,double lat,tops::Vec centre,
                         const tops::State& state,double step,bool trace=true){
    constexpr double rad=.017453292519943295,e2=.0066943799901413165;
    double a=lon*rad,b=lat*rad,c=std::cos(b),s=std::sin(b);
    tops::Vec east{-std::sin(a),std::cos(a),0},up{c*std::cos(a),c*std::sin(a),s};
    auto north=up.cross(east);
    double q=1-e2*s*s,N=6378137/std::sqrt(q),M=N*(1-e2)/q;
    auto sample=[&](double x,double y,tops::Vec& point){
        double h,L=lon+x/(rad*N*c),B=lat+y/(rad*M);
        if(!dem.mapHeight(L,B,h))return false;
        point=ecef(L,B,h)-centre;
        return true;
    };
    return integrateRtc(east,north,up,state.pos-centre,state.vel,step,sample,trace);
}
}
