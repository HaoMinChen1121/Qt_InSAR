#pragma once
#include <QRect>
#include "services/grd/RdFacet.h"
namespace grdrd {
struct MeshNode {tops::Vec xyz{};double col=0,line=0;bool valid=false;};
struct RadarXY {double x,y;};
// Sutherland-Hodgman in pixel-local coordinates. Polygon never exceeds 7 vertices.
inline double overlapArea(RadarXY a,RadarXY b,RadarXY c){
    RadarXY p[10]={a,b,c},q[10];int n=3;
    for(int side=0;side<4;++side){
        auto distance=[&](RadarXY v){return .5+(side&1?-1.:1.)*(side<2?v.x:v.y);};
        int m=0;
        for(int k=0;k<n;++k){
            auto u=p[k],v=p[(k+1)%n];
            double d=distance(u),e=distance(v);
            if(d>=0)q[m++]=u;
            if(d*e<0){double t=d/(d-e);q[m++]={u.x+t*(v.x-u.x),u.y+t*(v.y-u.y)};}
        }
        if(m<3)return 0;
        std::copy_n(q,m,p);n=m;
    }
    double s=0;
    for(int i=0;i<n;++i)s+=p[i].x*p[(i+1)%n].y-p[i].y*p[(i+1)%n].x;
    return .5*std::abs(s);
}
struct MeshBin {double beta=0,gamma=0,coverage=0;unsigned mask=0;};
inline void projectFacet(const MeshNode& a,const MeshNode& b,const MeshNode& c,
                         const tops::State& state,const QRect& rect,std::vector<MeshBin>& bins){
    if(!a.valid||!b.valid||!c.valid)return;
    double det=(b.col-a.col)*(c.line-a.line)-(b.line-a.line)*(c.col-a.col);
    if(std::abs(det)<1e-12)return;
    auto normal=(b.xyz-a.xyz).cross(c.xyz-a.xyz);
    if(normal.dot(a.xyz)<0)normal=normal*(-1.);
    auto look=state.pos-(a.xyz+b.xyz+c.xyz)*(1./3);
    look=look*(1./look.norm());
    auto axis=state.vel.cross(look);
    axis=axis*((axis.dot(a.xyz)<0?-1.:1.)/axis.norm());
    double beta=normal.dot(axis),gamma=normal.dot(look);
    unsigned mask=0;
    if(beta<=0||det<0)mask|=Layover;
    if(gamma<=0)mask|=Shadow;
    if(std::min(std::abs(beta),std::abs(gamma))<.05*normal.norm())mask|=Grazing;
    int left=std::max(rect.left(),int(std::floor(std::min({a.col,b.col,c.col})+.5)));
    int right=std::min(rect.right(),int(std::floor(std::max({a.col,b.col,c.col})+.5)));
    for(int y=rect.top();y<=rect.bottom();++y)for(int x=left;x<=right;++x){
        double area=overlapArea({a.col-x,a.line-y},{b.col-x,b.line-y},{c.col-x,c.line-y});
        if(area<1e-12)continue;
        auto& z=bins[(y-rect.top())*rect.width()+x-rect.left()];
        z.coverage+=area;z.mask|=mask;
        z.beta+=area*std::abs(beta/det);z.gamma+=area*std::abs(gamma/det);
    }
}
}
