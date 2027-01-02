#pragma once
#include <QJsonObject>
#include <cmath>
#include <algorithm>
namespace los {
// Online centered covariance for z = a + b E + c N. Diagnostic only.
struct Plane {
    double n=0,x=0,y=0,z=0,xx=0,xy=0,yy=0,xz=0,yz=0,zz=0;
    void add(double e,double north,double v){
        double dx=e-x,dy=north-y,dz=v-z;
        ++n;x+=dx/n;y+=dy/n;z+=dz/n;
        xx+=dx*(e-x);xy+=dx*(north-y);yy+=dy*(north-y);
        xz+=dx*(v-z);yz+=dy*(v-z);zz+=dz*(v-z);
    }
    QJsonObject report()const{
        double det=xx*yy-xy*xy;
        if(n<4||det<=1e-12*xx*yy)return {};
        double b=(yy*xz-xy*yz)/det,c=(xx*yz-xy*xz)/det;
        double residual=std::max(0.,zz-b*xz-c*yz);
        QJsonObject r{{"pixels",n},{"eastMmKm",b},{"northMmKm",c},{"residualRmsMm",std::sqrt(residual/n)},
          {"centerEastKm",x},{"centerNorthKm",y},{"centerMm",z}};
        if(zz>0)r["rSquared"]=1-residual/zz;
        return r;
    }
};
struct Stats {
    double n=0,sum=0,sq=0,absSum=0,peak=0;
    void add(double x){++n;sum+=x;sq+=x*x;absSum+=std::abs(x);peak=std::max(peak,std::abs(x));}
    QJsonObject json()const{
        if(!n)return {};
        return {{"pixels",n},{"meanMm",sum/n},{"maeMm",absSum/n},{"rmsMm",std::sqrt(sq/n)},{"maxAbsMm",peak}};
    }
};
} // namespace los
