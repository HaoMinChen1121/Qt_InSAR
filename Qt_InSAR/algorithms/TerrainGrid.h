#pragma once
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <QString>
#include <memory>
#include <vector>
#include <cmath>

// Registration worker owns the transform. Heights are ellipsoidal metres.
class TerrainGrid {
    std::unique_ptr<OGRCoordinateTransformation, decltype(&OCTDestroyCoordinateTransformation)>
        transform{nullptr, OCTDestroyCoordinateTransformation};
    int w=0,h=0;
    double inverse[6]{};
    std::vector<float> data;
public:
    QString crs;
    bool open(const QString& path) {
        transform.reset();
        GDALAllRegister();
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        double gt[6];
        if(!ds || !ds->GetRasterCount() || !ds->GetSpatialRef() ||
           ds->GetGeoTransform(gt)!=CE_None || !GDALInvGeoTransform(gt,inverse))return false;
        OGRSpatialReference native(*ds->GetSpatialRef()),ecef;
        if(native.IsCompound() || !(native.IsProjected() || native.IsGeographic()) ||
           ecef.importFromEPSG(4978)!=OGRERR_NONE)return false;
        native.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        crs=QString::fromUtf8(native.GetName());
        auto band=ds->GetRasterBand(1);
        w=band->GetXSize();h=band->GetYSize();
        if(w<2 || h<2 || qint64(w)*h>500000000 || GDALDataTypeIsComplex(band->GetRasterDataType()))return false;
        data.resize(size_t(w)*h);
        if(band->RasterIO(GF_Read,0,0,w,h,data.data(),w,h,GDT_Float32,0,0)!=CE_None)return false;
        const double scale=band->GetScale(),offset=band->GetOffset();
        auto mask=band->GetMaskBand();
        std::vector<unsigned char> row(w,255);
        for(int y=0;y<h;++y){
            if(!(band->GetMaskFlags()&GMF_ALL_VALID) && (!mask ||
               mask->RasterIO(GF_Read,0,y,w,1,row.data(),w,1,GDT_Byte,0,0)!=CE_None))return false;
            for(int x=0;x<w;++x){
                auto& z=data[y*w+x];
                z=row[x]?float(z*scale+offset):float(NAN);
            }
        }
        transform.reset(OGRCreateCoordinateTransformation(&ecef,&native));
        return bool(transform);
    }
    bool sample(double x,double y,double z,double& height) const {
        if(!transform || !transform->Transform(1,&x,&y,&z))return false;
        const double u=inverse[0]+inverse[1]*x+inverse[2]*y-.5;
        const double v=inverse[3]+inverse[4]*x+inverse[5]*y-.5;
        if(!(u>=0 && v>=0 && u<=w-1 && v<=h-1))return false;
        const int i=qMin(int(u),w-2),j=qMin(int(v),h-2);
        height=0;
        for(int b=0;b<2;++b)for(int a=0;a<2;++a){
            double weight=(a?u-i:1-(u-i))*(b?v-j:1-(v-j));
            if(weight==0)continue;
            double value=data[(j+b)*w+i+a];
            if(!(value>=-500 && value<=9000))return false;
            height+=weight*value;
        }
        return true;
    }
};
