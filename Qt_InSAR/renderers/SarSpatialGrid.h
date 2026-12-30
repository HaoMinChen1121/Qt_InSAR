#pragma once
#include <gdal_priv.h>
#include <QString>
#include <cmath>
namespace sarDisplay {
enum class GridMatch { Exact, IntegerOffset, Resample, Unknown };
inline QString gridText(GridMatch m){
    switch(m){
    case GridMatch::Exact:return "定位格网一致";
    case GridMatch::IntegerOffset:return "整像元偏移，需先对齐";
    case GridMatch::Resample:return "格网不同，需重采样或配准";
    default:return "定位信息不足或不兼容";
    }
}
inline GridMatch compareGrid(GDALDataset* a,GDALDataset* b){
    using M=GridMatch;
    if(!a||!b)return M::Unknown;
    bool sameSize=a->GetRasterXSize()==b->GetRasterXSize()&&a->GetRasterYSize()==b->GetRasterYSize();
    auto area=[](GDALDataset* d){
        auto v=d->GetMetadataItem("AREA_OR_POINT");
        return QString::fromLatin1(v?v:"Area");
    };
    if(area(a)!=area(b))return M::Resample;
    auto same=[](const OGRSpatialReference* s,const OGRSpatialReference* t){return s&&t&&s->IsSame(t);};
    int n=a->GetGCPCount();
    if(n!=b->GetGCPCount())return M::Unknown;
    if(n){
        if(n<3||!same(a->GetGCPSpatialRef(),b->GetGCPSpatialRef()))return M::Unknown;
        double fit[6];
        if(!GDALGCPsToGeoTransform(n,a->GetGCPs(),fit,TRUE))return M::Unknown;
        for(int i=0;i<n;++i){
            const auto& u=a->GetGCPs()[i];const auto& v=b->GetGCPs()[i];
            if(!(std::isfinite(u.dfGCPLine)&&std::isfinite(u.dfGCPPixel)&&
                u.dfGCPLine==v.dfGCPLine&&u.dfGCPPixel==v.dfGCPPixel&&
                std::abs(u.dfGCPX-v.dfGCPX)<=1e-6&&std::abs(u.dfGCPY-v.dfGCPY)<=1e-6&&
                std::abs(u.dfGCPZ-v.dfGCPZ)<=1e-3))return M::Resample;
        }
    }
    double x[6],y[6],inv[6];
    auto ax=a->GetGeoTransform(x),by=b->GetGeoTransform(y);
    if(ax!=by)return M::Unknown;
    if(ax!=CE_None)return n&&sameSize?M::Exact:M::Unknown;
    if(!same(a->GetSpatialRef(),b->GetSpatialRef())||!GDALInvGeoTransform(x,inv))return M::Unknown;
    for(int i=0;i<6;++i){
        if(!std::isfinite(x[i])||!std::isfinite(y[i]))return M::Unknown;
        if(i%3&&x[i]!=y[i])return M::Resample;
    }
    double dx=inv[1]*(y[0]-x[0])+inv[2]*(y[3]-x[3]);
    double dy=inv[4]*(y[0]-x[0])+inv[5]*(y[3]-x[3]);
    if(sameSize&&std::abs(dx)<1e-7&&std::abs(dy)<1e-7)return M::Exact;
    if(std::abs(dx-std::round(dx))<1e-7&&std::abs(dy-std::round(dy))<1e-7&&
       dx<a->GetRasterXSize()&&dy<a->GetRasterYSize()&&dx>-b->GetRasterXSize()&&dy>-b->GetRasterYSize())return M::IntegerOffset;
    return M::Resample;
}
inline bool aligned(GDALDataset* a,GDALDataset* b){return compareGrid(a,b)==GridMatch::Exact;}
}
