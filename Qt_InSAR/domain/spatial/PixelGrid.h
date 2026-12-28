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
class PixelProbe {
    std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds{nullptr,GDALClose};
    PixelGrid grid;
public:
    bool open(const QString& path){
        ds.reset(static_cast<GDALDataset*>(GDALOpenEx(path.toUtf8().constData(),GDAL_OF_RASTER|GDAL_OF_READONLY,nullptr,nullptr,nullptr)));
        double gt[6];
        if(!ds||!ds->GetSpatialRef()||ds->GetGeoTransform(gt)!=CE_None||ds->GetRasterCount()<1||
           GDALDataTypeIsComplex(ds->GetRasterBand(1)->GetRasterDataType())||
           !grid.init(gt,ds->GetRasterXSize(),ds->GetRasterYSize())){
            ds.reset();return false;
        }
        return true;
    }
    PixelRead read(double x,double y)const{
        PixelRead p;
        if(!ds){p.state=SampleState::Error;return p;}
        if(!grid.locate(x,y,p.col,p.row))return p;
        p.state=SampleState::Error;
        auto band=ds->GetRasterBand(1);
        auto fetch=[&](GDALRasterBand* b,void* v,GDALDataType type){
            return b&&b->RasterIO(GF_Read,p.col,p.row,1,1,v,1,1,type,0,0)==CE_None;
        };
        GByte mask=255;
        if(!(band->GetMaskFlags()&GMF_ALL_VALID)&&!fetch(band->GetMaskBand(),&mask,GDT_Byte))return p;
        if(!mask){p.state=SampleState::Missing;return p;}
        double raw;
        if(!fetch(band,&raw,GDT_Float64))return p;
        int has=0;
        double nd=band->GetNoDataValue(&has);
        if(!std::isfinite(raw)||(has&&raw==nd)){p.state=SampleState::Missing;return p;}
        p.value=raw*band->GetScale()+band->GetOffset();
        if(std::isfinite(p.value))p.state=SampleState::Valid;
        return p;
    }
};
inline double boundedShift(double delta,double lo,double hi,double minFull,double maxFull){
    if(hi-lo>=maxFull-minFull)return (minFull+maxFull-lo-hi)*0.5;
    return std::fmax(minFull-lo,std::fmin(maxFull-hi,delta));
}
}
