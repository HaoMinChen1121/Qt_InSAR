#pragma once
#include "domain/spatial/PixelGrid.h"

namespace spatial {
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
}
