#pragma once
#include "renderers/SarDisplayEngine.h"
#include <QJsonObject>
#include <QJsonArray>
namespace sarDisplay {
inline QJsonObject summarize(QVector<double>& v){
    if(v.isEmpty())return {};
    std::sort(v.begin(),v.end());
    double lo=v[(v.size()-1)/50],hi=v[(v.size()-1)*49/50];
    if(hi<=lo){lo=v.first();hi=v.last();}
    double mean=0,m2=0;int count=0;
    QVector<int> bins(256,0);
    for(double x:v){
        auto delta=x-mean;mean+=delta/++count;m2+=delta*(x-mean);
        ++bins[hi>lo?int(255*std::clamp((x-lo)/(hi-lo),0.,1.)):128];
    }
    QJsonArray hist;for(int n:bins)hist.append(n);
    return {{"count",count},{"mean",mean},{"std",std::sqrt(m2/count)},{"min",v.first()},
        {"max",v.last()},{"lo",lo},{"hi",hi},{"bins",hist}};
}
inline QJsonObject channels(Recipe s,Cancel stop){
    auto d=openDisplay(s.a.path);if(!d)return {};
    QRect r(0,0,d->GetRasterXSize(),d->GetRasterYSize());
    QSize size(qMin(512,r.width()),qMin(512,r.height()));
    QVector<float> a,b;
    if(!window(s.a,r,size,a,stop)||!window(s.b,r,size,b,stop))return {};
    QVector<double> u,v,ratio,diff;
    for(int i=0;i<a.size();++i){
        if(!std::isfinite(a[i])||!std::isfinite(b[i]))continue;
        u.append(10*std::log10(double(a[i])));v.append(10*std::log10(double(b[i])));
        ratio.append(u.last()-v.last());diff.append(double(a[i])-b[i]);
    }
    return {{"VV dB",summarize(u)},{"VH dB",summarize(v)},{"VV/VH dB",summarize(ratio)},
            {"VV−VH 线性",summarize(diff)}};
}
}
