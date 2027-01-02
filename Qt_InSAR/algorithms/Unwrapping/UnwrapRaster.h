#include "products/ProductDirectory.h"
#include "core/Utilities/Version.h"
#include <QJsonArray>
#pragma once
#include "algorithms/Unwrapping/QualityUnwrap.h"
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
    std::vector<unsigned char> reasons;
    auto phase=read(p.phasePath),weight=read(p.coherencePath);
    {
        reasons.resize(w*h);
        auto concentration=read(p.concentrationPath);
        std::vector<float> mask;
        if(!p.maskPath.isEmpty())mask=read(p.maskPath);
        for(int i=0;i<w*h;++i){
            float c=weight[i],k=concentration[i];
            // Mutually exclusive first rejection, also for NaN and zero weights.
            reasons[i]=!mask.empty() && !(mask[i]>0)?1:
                !(std::abs(phase[i])<=3.141594)?2:
                !(c>=0 && c<=1 && k>=0 && k<=1)?3:
                c<p.coherenceThreshold?4:k<p.concentrationThreshold?5:!(c*k>0)?6:0;
            weight[i]=reasons[i]?0.f:c*k;
        }
    }
    auto r=solve(phase,weight,w,h,p.minRegionSize,progress);
    require(!p.outputDir.isEmpty() && QDir().mkpath(p.outputDir),"Cannot create output directory");
    productdir::Run dir(p.outputDir,"S1","05_UNWRAP",p.phasePath,{},p.polarization);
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
        if(type==GDT_Int32)require(b->SetNoDataValue((file.endsWith("_components.tif")||file.endsWith("_clusters.tif"))?0:-2147483647)==CE_None,file);
        if(type==GDT_Float32)require(b->SetNoDataValue(-9999)==CE_None && b->SetUnitType("rad")==CE_None,file);
        require(b->RasterIO(GF_Write,0,0,w,h,data,w,h,type,0,0)==CE_None,file);
        CPLErrorReset();dst.reset();require(CPLGetLastErrorType()<CE_Failure,file);
    };
    const auto file=base+"_unw_phase.tif";
    write(file,phase.data(),GDT_Float32);
    write(base+"_local_phase.tif",r.local.data(),GDT_Float32);
    write(base+"_mask.tif",r.mask.data(),GDT_Byte);
    write(base+"_components.tif",r.components.data(),GDT_Int32);
    write(base+"_rewrap_error.tif",r.residual.data(),GDT_Float32);
    write(base+"_cycles_right.tif",r.rightCycles.data(),GDT_Int32);
    write(base+"_cycles_down.tif",r.downCycles.data(),GDT_Int32);
    int counts[8]={},candidates=0,allCandidates=0;
    for(int i=0;i<w*h;++i){
        if(!reasons[i] && !r.mask[i])reasons[i]=7;
        ++counts[reasons[i]];
        for(int v:{r.rightCycles[i],r.downCycles[i]})
            if(v!=-2147483647 && v!=0){++allCandidates;if(r.mask[i])++candidates;}
    }
    write(base+"_reason.tif",reasons.data(),GDT_Byte);
    const char* names[]={"kept","externalMask","invalidPhase","invalidQuality","lowCoherence",
                         "lowConcentration","zeroWeight","otherComponent"};
    QJsonObject causes;
    for(int i=0;i<8;++i)causes[QString::number(i)+"_"+names[i]]=counts[i];
    QJsonObject info{{"algorithm","quality-guided maximum spanning forest v6.4.3"},{"mapGrid",p.mapGrid},
        {"phase",p.phasePath},{"coherence",p.coherencePath},{"concentration",p.concentrationPath},
        {"externalMask",p.maskPath},{"coherenceMin",p.coherenceThreshold},{"concentrationMin",p.concentrationThreshold},
        {"eligible",r.eligible},{"regions",r.regions},{"kept",r.kept},{"referenceColumn",r.reference%w},
        {"referenceRow",r.reference/w},{"referencePhaseRad",r.referencePhase},{"rewrapRmseRad",r.rewrapRmse},
        {"edges",r.edges},{"edgesOverPi",r.conflicts}};
    // Mark both endpoints, then group 8-connected endpoints inside a single island.
    r.local.clear();r.local.shrink_to_fit();
    std::vector<int> labels(w*h);
    auto candidate=[](int v){return v!=0 && v!=-2147483647;};
    for(int i=0;i<w*h;++i){
        if(candidate(r.rightCycles[i]))labels[i]=labels[i+1]=-1;
        if(candidate(r.downCycles[i]))labels[i]=labels[i+w]=-1;
    }
    QJsonArray clusters;
    std::vector<int> queue;
    for(int i=0;i<w*h;++i)if(labels[i]==-1){
        int id=clusters.size()+1,x0=w,y0=h,x1=0,y1=0,total=0,peak=0;
        labels[i]=id;queue.clear();queue.push_back(i);
        for(size_t k=0;k<queue.size();++k){
            int p0=queue[k],x=p0%w,y=p0/w;
            x0=qMin(x,x0);y0=qMin(y,y0);x1=qMax(x,x1);y1=qMax(y,y1);
            for(int v:{r.rightCycles[p0],r.downCycles[p0]})if(candidate(v)){
                ++total;peak=qMax(peak,std::abs(v));
            }
            for(int yy=qMax(0,y-1);yy<=qMin(h-1,y+1);++yy)
                for(int xx=qMax(0,x-1);xx<=qMin(w-1,x+1);++xx){
                    int j=yy*w+xx;
                    if(labels[j]==-1 && r.components[j]==r.components[i]){
                        labels[j]=id;queue.push_back(j);
                    }
                }
        }
        clusters.append(QJsonObject{{"cluster",id},{"component",r.components[i]},{"candidateEdges",total},
            {"peakAbsCycles",peak},{"bbox",QJsonArray{x0,y0,x1,y1}}});
    }
    write(base+"_cycle_clusters.tif",labels.data(),GDT_Int32);
    info["cycleClusters"]=clusters;
    QJsonArray regions;
    int allEdges=0;
    for(const auto& a:r.islands){
        allEdges+=a.edges;
        regions.append(QJsonObject{{"id",a.id},{"pixels",a.size},{"referenceColumn",a.reference%w},
            {"referenceRow",a.reference/w},{"referencePhaseRad",a.phase},{"meanWeight",a.sumWeight/a.size},
            {"rewrapRmseRad",std::sqrt(a.square/a.size)},{"edges",a.edges},{"edgesOverPi",a.conflicts}});
    }
    info["independentRegions"]=regions;
    info["localOutput"]=QFileInfo(base+"_local_phase.tif").fileName();
    info["localKept"]=r.independentKept;
    info["localEdges"]=allEdges;
    info["localCycleCandidates"]=allCandidates;
    info["belowMinimum"]=r.eligible-r.independentKept;
    info["version"]=INSAR_VERSION;
    info["minimumRegionSize"]=p.minRegionSize;
    info["reasonCounts"]=causes;
    info["cycleCandidateEdges"]=candidates;
    info["secondLargestPixels"]=r.secondLargest;
    info["componentPolicy"]="4-neighbour, main output ID 1 only, local output independent references";
    info["radarLookup"]=p.radarLookup;info["output"]=QFileInfo(file).fileName();
    QSaveFile report(dir.path()+"/unwrap_quality.json");
    auto bytes=QJsonDocument(info).toJson();
    require(report.open(QIODevice::WriteOnly) && report.write(bytes)==bytes.size() && report.commit(),"Cannot save unwrap report");
    progress(100);
    dir.setAutoRemove(false);
    return file;
}
}
