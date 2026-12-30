#pragma once
#include "RdInverse.h"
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
inline bool facetFactor(const TerrainGrid& dem,double lon,double lat,tops::Vec centre,const tops::State& state,double& factor){
    // Central differences over a 30 m support, sampled in geodetic coordinates.
    double dy=15./111320.,dx=dy/std::cos(lat*0.017453292519943295);
    auto sample=[&](double x,double y,tops::Vec& p){
        double h;
        if(!dem.mapHeight(x,y,h))return false;
        p=ecef(x,y,h);return true;
    };
    tops::Vec e,w,n,s;
    if(!sample(lon+dx,lat,e)||!sample(lon-dx,lat,w)||!sample(lon,lat+dy,n)||!sample(lon,lat-dy,s))return false;
    return projectedFactor((e-w).cross(n-s),ecef(lon,lat,1)-ecef(lon,lat,0),state.pos-centre,state.vel,factor);
}
}
