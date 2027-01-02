#pragma once
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <cmath>
#include <memory>
#include <QString>
namespace spatial {
struct PixelGrid {
    int width=0,height=0;
    double gt[6]{},inv[6]{};
    bool init(const double* transform,int w,int h){
        width=height=0;
        if(w<=0||h<=0||!transform)return false;
        for(int i=0;i<6;++i){
            if(!std::isfinite(transform[i]))return false;
            gt[i]=transform[i];
        }
        if(!GDALInvGeoTransform(gt,inv))return false;
        for(double v:inv)if(!std::isfinite(v))return false;
        width=w;height=h;return true;
    }
    // GDAL exposes corner transforms for both Area and Point.
    void inverse(double x,double y,double& c,double& r)const{
        x-=gt[0];y-=gt[3];
        c=inv[1]*x+inv[2]*y;r=inv[4]*x+inv[5]*y;
    }
    bool locate(double x,double y,int& col,int& row)const{
        double c,r;inverse(x,y,c,r);
        auto snap=[](double v){return std::abs(v-std::round(v))<=1e-9?std::round(v):v;};
        c=snap(c);r=snap(r);
        if(!(c>=0&&r>=0&&c<width&&r<height))return false;
        col=int(std::floor(c));row=int(std::floor(r));return true;
    }
    bool aligned(const double* other)const{
        if(!width||!other)return false;
        for(int i:{0,width})for(int j:{0,height}){
            double c,r;
            inverse(other[0]+i*other[1]+j*other[2],other[3]+i*other[4]+j*other[5],c,r);
            if(!(std::hypot(c-i,r-j)<=1e-6))return false;
        }
        return true;
    }
};
inline bool sameHorizontal(const QString& a,const QString& b){
    if(a.isEmpty()||b.isEmpty())return false;
    if(a==b)return true;
    OGRSpatialReference s,t;
    if(s.importFromWkt(a.toUtf8().constData())!=OGRERR_NONE||t.importFromWkt(b.toUtf8().constData())!=OGRERR_NONE)return false;
    for(auto p:{&s,&t}){
        if(p->IsCompound()&&p->StripVertical()!=OGRERR_NONE)return false;
        if(p->GetAxesCount()==3&&p->DemoteTo2D(nullptr)!=OGRERR_NONE)return false;
        if(!p->IsProjected()&&!p->IsGeographic())return false;
        p->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    }
    return s.IsSame(&t);
}
enum class SampleState { Outside, Missing, Error, Valid };
struct PixelRead {
    int col=-1,row=-1;
    double value=0;
    SampleState state=SampleState::Outside;
};
inline double boundedShift(double delta,double lo,double hi,double minFull,double maxFull){
    if(hi-lo>=maxFull-minFull)return (minFull+maxFull-lo-hi)*0.5;
    return std::fmax(minFull-lo,std::fmin(maxFull-hi,delta));
}
}
