#pragma once
#include "algorithms/Deformation/LosProfile.h"
namespace losprobe {
struct Diagnostics {
    int n=0,nh=0;
    double bias=NAN,mae=NAN,rms=NAN,p95=NAN,r=NAN,intercept=NAN;
    QVector<double> bends;
    static QString fmt(double v){return std::isfinite(v)?QString::number(v,'f',3):QString("—");}
    QString label()const{
        return QString("全线配对 %1    Bias %2    MAE %3    RMSE %4    |差| P95 %5 mm     LOS–DEM r %6 (n=%7)")
            .arg(n).arg(fmt(bias),fmt(mae),fmt(rms),fmt(p95),fmt(r)).arg(nh);
    }
    explicit Diagnostics(const Profile& p){
        double a=0,b=0,c=0,x=0,y=0,xx=0,yy=0,xy=0,d=0;
        QVector<double> v;
        for(auto& s:p.samples){
            if(std::isfinite(s.delta)){a+=s.delta;b+=std::abs(s.delta);c+=s.delta*s.delta;v<<std::abs(s.delta);}
            if(!std::isfinite(s.local))continue;
            d+=s.distance;
            if(!std::isfinite(s.elevation))continue;
            ++nh;double dx=s.local-x,dy=s.elevation-y;x+=dx/nh;y+=dy/nh;
            xx+=dx*(s.local-x);yy+=dy*(s.elevation-y);xy+=dx*(s.elevation-y);
        }
        if(p.valid)intercept=p.mean-p.slope*d/(1000*p.valid);
        n=v.size();
        if(n){bias=a/n;mae=b/n;rms=std::sqrt(c/n);std::sort(v.begin(),v.end());
            double i=.95*(n-1);p95=v[int(i)]+(i-int(i))*(v[qCeil(i)]-v[int(i)]);}
        if(nh>=3&&xx>0&&yy>0)r=xy/std::sqrt(xx*yy);
        if(!p.line.isEmpty())bends<<0;
        for(int i=1;i<p.line.size();i++)bends<<bends.last()+QLineF(p.line[i-1],p.line[i]).length();
    }
};
}
