#pragma once
#include "QualityUnwrap.h"
#include "domain/params/UnwrappingParams.h"
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <memory>

namespace unwrap {
inline QString run(const UnwrappingParams& p,const Progress& progress){
    GDALAllRegister();
    using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
    auto require=[](bool condition,QString message){
        if(!condition)throw std::runtime_error(message.toUtf8().constData());
    };
    require(p.coherenceThreshold>=0 && p.coherenceThreshold<=1 &&
            p.concentrationThreshold>=0 && p.concentrationThreshold<=1,"Invalid thresholds");
    int w=0,h=0;
    double gt[6]{};
    OGRSpatialReference crs;
    auto read=[&](const QString& path){
        DS ds(static_cast<GDALDataset*>(GDALOpen(path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        require(ds && ds->GetRasterCount()==1 && !GDALDataTypeIsComplex(ds->GetRasterBand(1)->GetRasterDataType()),
                QStringLiteral("需要单波段实数栅格 %1").arg(path));
        int x=ds->GetRasterXSize(),y=ds->GetRasterYSize();
        double geo[6]{};
        auto srs=ds->GetSpatialRef();
        bool located=ds->GetGeoTransform(geo)==CE_None;
        require(p.mapGrid?(srs && located):(!srs && !located),QStringLiteral("输入坐标类型错误 %1").arg(path));
        if(!w){
            w=x;h=y;
            require(w>0 && h>0 && qint64(w)*h<=100000000,"Raster exceeds in-memory limit");
            if(p.mapGrid){crs=*srs;std::copy(geo,geo+6,gt);}
        }
        require(w==x && h==y && (!p.mapGrid || crs.IsSame(srs)),QStringLiteral("栅格尺寸或 CRS 不一致 %1").arg(path));
        if(p.mapGrid)for(int i=0;i<6;++i)require(std::abs(gt[i]-geo[i])<1e-8,QStringLiteral("栅格未对齐 %1").arg(path));
        std::vector<float> values(w*h);
        auto b=ds->GetRasterBand(1);
        require(b->RasterIO(GF_Read,0,0,w,h,values.data(),w,h,GDT_Float32,0,0)==CE_None,path);
        if(!(b->GetMaskFlags()&GMF_ALL_VALID)){
            std::vector<unsigned char> valid(w*h);
            auto mask=b->GetMaskBand();
            require(mask && mask->RasterIO(GF_Read,0,0,w,h,valid.data(),w,h,GDT_Byte,0,0)==CE_None,path);
            for(int i=0;i<w*h;++i)if(!valid[i])values[i]=NAN;
        }
        return values;
    };
    progress(1);
    auto phase=read(p.phasePath),weight=read(p.coherencePath);
    {
        auto concentration=read(p.concentrationPath);
        std::vector<float> mask;
        if(!p.maskPath.isEmpty())mask=read(p.maskPath);
        for(int i=0;i<w*h;++i){
            float c=weight[i],k=concentration[i];
            bool valid=std::abs(phase[i])<=3.141594 && c>=p.coherenceThreshold && c<=1 &&
                       k>=p.concentrationThreshold && k<=1 && (mask.empty() || mask[i]>0);
            weight[i]=valid?c*k:0.f;
        }
    }
    auto r=solve(phase,weight,w,h,p.minRegionSize,progress);
    require(!p.outputDir.isEmpty() && QDir().mkpath(p.outputDir),"Cannot create output directory");
    QTemporaryDir dir(QDir(p.outputDir).filePath("S1_unwrap_XXXXXX"));
    require(dir.isValid(),"Cannot create unwrap run");
    require(!p.polarization.isEmpty() && !p.polarization.contains('/') && !p.polarization.contains('\\'),"Bad polarization");
    QString base=dir.path()+"/S1_"+p.polarization;
    auto write=[&](QString file,void* data,GDALDataType type){
        auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
        require(driver,"GTiff unavailable");
        DS dst(driver->Create(file.toUtf8().constData(),w,h,1,type,nullptr),GDALClose);
        require(bool(dst),file);
        if(p.mapGrid)require(dst->SetSpatialRef(&crs)==CE_None && dst->SetGeoTransform(gt)==CE_None,file);
        auto b=dst->GetRasterBand(1);
        if(type==GDT_Float32)require(b->SetNoDataValue(-9999)==CE_None && b->SetUnitType("rad")==CE_None,file);
        require(b->RasterIO(GF_Write,0,0,w,h,data,w,h,type,0,0)==CE_None,file);
        CPLErrorReset();dst.reset();require(CPLGetLastErrorType()<CE_Failure,file);
    };
    const auto file=base+"_unw_phase.tif";
    write(file,phase.data(),GDT_Float32);
    write(base+"_mask.tif",r.mask.data(),GDT_Byte);
    QJsonObject info{{"algorithm","quality-guided maximum spanning tree v6.2"},{"mapGrid",p.mapGrid},
        {"phase",p.phasePath},{"coherence",p.coherencePath},{"concentration",p.concentrationPath},
        {"externalMask",p.maskPath},{"coherenceMin",p.coherenceThreshold},{"concentrationMin",p.concentrationThreshold},
        {"eligible",r.eligible},{"regions",r.regions},{"kept",r.kept},{"referenceColumn",r.reference%w},
        {"referenceRow",r.reference/w},{"referencePhaseRad",r.referencePhase},{"rewrapRmseRad",r.rewrapRmse},
        {"edges",r.edges},{"edgesOverPi",r.conflicts}};
    info["radarLookup"]=p.radarLookup;info["output"]=QFileInfo(file).fileName();
    QSaveFile report(dir.path()+"/unwrap_quality.json");
    auto bytes=QJsonDocument(info).toJson();
    require(report.open(QIODevice::WriteOnly) && report.write(bytes)==bytes.size() && report.commit(),"Cannot save unwrap report");
    progress(100);
    dir.setAutoRemove(false);
    return file;
}
}
