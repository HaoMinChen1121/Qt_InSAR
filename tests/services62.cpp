#include "services/impl/FilterServiceImpl.h"
#include "services/impl/UnwrappingServiceImpl.h"
#include <QTemporaryDir>
#include <gdal_priv.h>
#include <cassert>
#include <cmath>
#include <complex>
int main(){
    GDALAllRegister();
    QTemporaryDir dir;assert(dir.isValid());
    auto make=[&](QString name,GDALDataType type){
        auto file=dir.path()+"/"+name+".tif";
        auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(file.toUtf8(),128,128,1,type,nullptr);
        assert(ds);
        auto band=ds->GetRasterBand(1);
        if(type==GDT_CFloat32){
            std::vector<std::complex<float>> a(128*128);
            for(int i=0;i<128*128;++i)a[i]=std::polar(1.f,.1f*(i%128));
            assert(band->RasterIO(GF_Write,0,0,128,128,a.data(),128,128,type,0,0)==CE_None);
        }else assert(band->Fill(.95)==CE_None);
        GDALClose(ds);
        return file;
    };
    FilterServiceImpl filter;UnwrappingServiceImpl uw;
    FilterParams f;f.complexPath=make("input",GDT_CFloat32);f.outputDir=dir.path();
    filter.setParams(f);
    UnwrappingParams p;p.mapGrid=false;p.polarization="VV";p.outputDir=dir.path();
    p.coherencePath=make("coh",GDT_Float32);p.concentrationPath=make("corr",GDT_Float32);
    QObject::connect(&filter,&IProcessingService::finished,[&](bool ok,QString path){assert(ok);p.phasePath=path;});
    filter.execute();assert(!p.phasePath.isEmpty());
    QString out;
    QObject::connect(&uw,&IProcessingService::finished,[&](bool ok,QString path){assert(ok);out=path;});
    uw.setParams(p);uw.execute();assert(!out.isEmpty());
    auto result=static_cast<GDALDataset*>(GDALOpen(out.toUtf8(),GA_ReadOnly));
    assert(result && !result->GetSpatialRef());
    float row[128];
    assert(result->GetRasterBand(1)->RasterIO(GF_Read,0,64,128,1,row,128,1,GDT_Float32,0,0)==CE_None);
    assert(std::abs(row[104]-row[24]-8)<.5);
    GDALClose(result);
}
