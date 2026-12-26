#pragma once
#include <cmath>
#include <QJsonObject>
namespace phaseScope {
// Same 2 x 2 support before any water masking or component filtering.
inline QJsonObject measure(const float* p,const float* c,const float* v,int w,int h,double threshold){
    int pixels=0,cells=0,residues=0;
    auto ok=[&](int i){return (!v||v[i]==1)&&std::abs(p[i])<=3.141594&&c[i]>0&&c[i]<=1&&c[i]>=threshold;};
    for(int i=0;i<w*h;++i){
        if(!ok(i))continue;
        ++pixels;
        if(i<w||i%w==0||!ok(i-1)||!ok(i-w)||!ok(i-w-1))continue;
        ++cells;
        int q[]={i,i-1,i-w-1,i-w,i};double sum=0;
        for(int j=0;j<4;++j)sum+=std::remainder(double(p[q[j]])-p[q[j+1]],6.283185307179586);
        residues+=std::abs(sum)>3.141592653589793;
    }
    return {{"threshold",threshold},{"pixels",pixels},{"cells",cells},{"residues",residues},{"stage","before water mask"}};
}
}
