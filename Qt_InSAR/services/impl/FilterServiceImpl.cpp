#include "FilterServiceImpl.h"

#include "domain/product/ProductManager.h"
#include "domain/SarComplexTypes.h"
#include "algorithms/GoldsteinFilter.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

FilterServiceImpl::FilterServiceImpl(QObject* parent)
    : IFilterService(parent) {}

void FilterServiceImpl::setParams(const FilterParams& params) { mParams = params;mCancelled=false; }
FilterParams FilterServiceImpl::params() const { return mParams; }

void FilterServiceImpl::preview()
{
    // TODO: 512×512 子集快速预览 (Phase 5)
    emit previewReady(QString());
}

#include <QTemporaryDir>
#include <memory>
#include <stdexcept>
void FilterServiceImpl::execute(){
    if(mRunning.exchange(true))return;

    QString output;
    try{
        GDALAllRegister();
        auto check=[&](bool ok){
            if(mCancelled)throw std::runtime_error("Filter cancelled");
            if(!ok)throw std::runtime_error("Goldstein filter or raster I/O failed");
        };
        using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
        DS src(static_cast<GDALDataset*>(GDALOpen(mParams.complexPath.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        double geo[6];
        check(src && src->GetRasterCount()==1 && !src->GetSpatialRef() && src->GetGeoTransform(geo)!=CE_None &&
              src->GetRasterBand(1)->GetRasterDataType()==GDT_CFloat32);
        const int w=src->GetRasterXSize(),h=src->GetRasterYSize();
        check(w>0 && h>0 && qint64(w)*h<=100000000);
        using Z=std::complex<float>;
        std::vector<Z> raw(w*h);
        check(src->GetRasterBand(1)->RasterIO(GF_Read,0,0,w,h,raw.data(),w,h,GDT_CFloat32,0,0)==CE_None);
        for(auto& z:raw)if(!std::isfinite(std::norm(z)))z=Z{};
        emit progressChanged(10,QStringLiteral("雷达网格 Goldstein 滤波"));
        auto filtered=sar::goldsteinFilter(raw.data(),w,h,mParams.goldsteinAlpha,mParams.goldsteinWindowSize,5,4096);
        check(filtered.size()==raw.size());
        std::vector<float> phase(w*h,-9999);
        for(int i=0;i<w*h;++i){
            if(raw[i]==Z{} || !std::isfinite(std::norm(filtered[i])))filtered[i]=Z{};
            if(filtered[i]!=Z{})phase[i]=std::arg(filtered[i]);
        }
        QString path=mParams.outputDir.isEmpty()?QFileInfo(mParams.inputProductId).absolutePath()+"/filter":mParams.outputDir;
        check(QDir().mkpath(path));
        QTemporaryDir dir(path+"/filter_XXXXXX");check(dir.isValid());
        QString base=dir.path()+"/S1_"+mParams.polarization+"_ifg_filtered";
        auto save=[&](QString file,GDALDataType type,void* data){
            auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");check(driver!=nullptr);
            DS dst(driver->Create(file.toUtf8().constData(),w,h,1,type,nullptr),GDALClose);
            check(bool(dst));
            auto b=dst->GetRasterBand(1);
            check(b->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None);
            check(b->RasterIO(GF_Write,0,0,w,h,data,w,h,type,0,0)==CE_None);
            CPLErrorReset();dst.reset();check(CPLGetLastErrorType()<CE_Failure);
        };
        if(mParams.saveComplex)save(base+".tif",GDT_CFloat32,filtered.data());
        save(base+"_phase.tif",GDT_Float32,phase.data());
        dir.setAutoRemove(false);
        output=base+"_phase.tif";
    }catch(const std::exception& e){emit errorOccurred(QString::fromUtf8(e.what()));}
    mRunning=false;
    emit finished(!output.isEmpty(),output);
}
void FilterServiceImpl::cancel(){mCancelled=true;}
bool FilterServiceImpl::isRunning() const{return mRunning;}
