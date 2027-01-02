#include "../domain/ProductDirectory.h"
#pragma once
#include "domain/spatial/InheritedGrid.h"
#include "domain/params/GeocodingParams.h"
#include <algorithm>
#include "../domain/Stage.h"
#include <QJsonObject>
#include <QJsonDocument>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <gdal_priv.h>
#include <functional>
#include <vector>
#include <memory>
#include <cmath>
#include <stdexcept>

// Reuse the Range-Doppler map built with the parent IFG orbit and terrain.
// Positive LUT entries are one-based row-major multilook radar pixel indices.
namespace radarGeo {
inline QString run(const QString& path,const std::function<void(int)>& tick,bool interpolate=false,int expectedEPSG=0){
    auto check=[](bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);};
    GDALAllRegister();
    QFileInfo fi(path);
    QFile report(fi.dir().filePath("unwrap_quality.json"));
    check(report.open(QIODevice::ReadOnly),"缺少或无法读取 unwrap_quality.json");
    auto q=QJsonDocument::fromJson(report.readAll()).object();
    check(q["mapGrid"].isBool() && !q["mapGrid"].toBool() && q["output"].toString()==fi.fileName(),
          "请选择报告对应的雷达网格解缠相位");
    auto lutPath=provenance::resolve(fi.dir(),q,"radarLookup");
    check(!lutPath.isEmpty() && QFileInfo(lutPath).isFile(),"找不到父产品雷达定位表，请检查关联路径");
    using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
    auto read=[](QString f){return DS(static_cast<GDALDataset*>(GDALOpen(f.toUtf8().constData(),GA_ReadOnly)),GDALClose);};
    auto src=read(path),lut=read(lutPath);
    check(src && lut && src->GetRasterCount()==1 && lut->GetRasterCount()==1 &&
          src->GetRasterBand(1)->GetRasterDataType()==GDT_Float32 && !src->GetSpatialRef() &&
          lut->GetRasterBand(1)->GetRasterDataType()==GDT_Int32 && lut->GetSpatialRef(),"相位或定位表波段类型、空间参考无效");
    int w=lut->GetRasterXSize(),h=lut->GetRasterYSize(),rw=src->GetRasterXSize(),rh=src->GetRasterYSize();
    double gt[6];
    check(qint64(rw)*rh<=100000000 && qint64(w)*h<=85000000 &&
          QString::fromUtf8(lut->GetMetadataItem("RADAR_SHAPE"))==QString("%1x%2").arg(rw).arg(rh) &&
          lut->GetGeoTransform(gt)==CE_None,"定位表尺寸或地理参考与雷达数据不符");
    spatial::PixelGrid grid;
    const auto* crs=lut->GetSpatialRef();
    check(grid.init(gt,w,h)&&(crs->IsProjected()||crs->IsGeographic()),"父产品仿射格网或坐标参考无效");
    const auto manifest=stage::read(fi.dir().filePath("unwrapped.qsar"));
    const auto declared=manifest["outputGrid"].toObject();
    auto target=spatial::inheritedGrid(lut.get(),q["outputGrid"].toObject());
    if(!declared.isEmpty())target=spatial::inheritedGrid(lut.get(),declared);
    if(expectedEPSG){
        OGRSpatialReference requested;
        requested.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        check(expectedEPSG>0&&requested.importFromEPSG(expectedEPSG)==OGRERR_NONE&&crs->IsSame(&requested),
              "目标 EPSG 与父产品距离多普勒格网冲突");
    }
    auto point=[](GDALDataset* ds){return QString::fromUtf8(ds->GetMetadataItem("AREA_OR_POINT"))=="Point";};
    auto aligned=[&](GDALDataset* ds){
        double t[6];
        return ds&&ds->GetRasterXSize()==w&&ds->GetRasterYSize()==h&&
            ds->GetGeoTransform(t)==CE_None&&grid.aligned(t)&&point(ds)==point(lut.get())&&
            ds->GetSpatialRef()&&crs->IsSame(ds->GetSpatialRef());
    };
    std::vector<float> phase(rw*rh);
    check(src->GetRasterBand(1)->RasterIO(GF_Read,0,0,rw,rh,phase.data(),rw,rh,GDT_Float32,0,0)==CE_None,"相位读取失败");
    const QString pol=fi.fileName().section('_',1,1),prefix="S1_"+pol+"_";
    productdir::Run dir(fi.absolutePath(),"S1","06_GEOCODE",path,{},pol);check(dir.isValid(),"无法创建输出目录");
    auto name=[&](QString suffix){return fi.dir().filePath(prefix+suffix+".tif");};
    QString offsetPath;
    DS offsets(nullptr,GDALClose);
    if(interpolate){
        const QString suffix="_radar_index.tif";
        check(lutPath.endsWith(suffix,Qt::CaseInsensitive),"定位表文件名不符合约定");
        offsetPath=lutPath.left(lutPath.size()-suffix.size())+"_radar_offset.tif";
        offsets=read(offsetPath);
        check(aligned(offsets.get())&&offsets->GetRasterCount()==2&&
              offsets->GetRasterBand(1)->GetRasterDataType()==GDT_Int16&&
              offsets->GetRasterBand(2)->GetRasterDataType()==GDT_Int16,"偏移表与定位格网不匹配，请核对文件或选择最近邻");
        auto shape=offsets->GetMetadataItem("RADAR_SHAPE");
        check(!shape||QString::fromUtf8(shape)==QString("%1x%2").arg(rw).arg(rh),"偏移表雷达尺寸不匹配");
    }
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");check(driver,"无法使用 GeoTIFF 驱动");
    QStringList outputs;
    auto output=[&](QString suffix,GDALDataType type){
        DS dst(driver->Create(dir.filePath(prefix+suffix+"_geo.tif").toUtf8(),w,h,1,type,nullptr),GDALClose);
        check(dst&&dst->SetSpatialRef(lut->GetSpatialRef())==CE_None&&dst->SetGeoTransform(gt)==CE_None,"写入输出格网失败");
        outputs.append(dir.filePath(prefix+suffix+"_geo.tif"));
        if(point(lut.get()))check(dst->SetMetadataItem("AREA_OR_POINT","Point")==CE_None,"写入像元约定失败");
        auto b=dst->GetRasterBand(1);
        check(b->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None,"写入无效值失败");
        if(type==GDT_Float32)b->SetUnitType("rad");
        return dst;
    };
    struct Aux {QString key;std::vector<unsigned> data;DS dst;};
    std::vector<Aux> aux;
    QJsonArray bands;
    auto add=[&](QString key,QString type,bool visible=false){
        bands.append(stage::band(prefix+key+"_geo.tif",pol,type,w,h,visible));
    };
    add("unw_phase","phase",true);
    for(QString key:QStringList{"conncomp","components","mask","reliability","reason"}){
        if(!QFileInfo(name(key)).isFile())continue;
        auto d=read(name(key));
        check(d&&d->GetRasterXSize()==rw&&d->GetRasterYSize()==rh&&d->GetRasterCount()==1&&!d->GetSpatialRef(),"质量图层格网无效");
        bool labels=key=="conncomp"||key=="components";
        Aux a{key,std::vector<unsigned>(rw*rh),output(key,labels?GDT_UInt32:GDT_Byte)};
        check(d->GetRasterBand(1)->RasterIO(GF_Read,0,0,rw,rh,a.data.data(),rw,rh,GDT_UInt32,0,0)==CE_None,"读取质量波段失败");
        aux.push_back(std::move(a));add(key,key);
    }
    check(!interpolate||(!aux.empty()&&aux.front().key=="conncomp"),"同域双线性需要 SNAPHU 连通域波段");
    auto dst=output("unw_phase",GDT_Float32);
    int has=0;float nd=float(src->GetRasterBand(1)->GetNoDataValue(&has));
    auto good=[&](int k){return std::isfinite(phase[k])&&(!has||phase[k]!=nd)&&phase[k]!=-9999;};
    DS delta(nullptr,GDALClose),reason(nullptr,GDALClose);
    std::vector<unsigned char> flags(w);
    std::vector<float> diff(w);
    if(interpolate){
        delta=output("interp_delta",GDT_Float32);reason=output("interp_reason",GDT_Byte);
        add("interp_delta","phase");add("interp_reason","interpolationReason");
    }
    int counts[7]={},overPi=0,changed=0;
    double sum=0,l1=0,l2=0,peak=0;
    std::vector<unsigned char> anomalous(interpolate?w*h:0);
    std::vector<int> histogram(65537);
    int peakIndex=-1,overHalf=0,overOne=0,overTwo=0;
    int valid=0,blended=0;
    std::vector<int> idx(w);std::vector<short> dx(w),dy(w);
    std::vector<float> row(w);std::vector<unsigned> codes(w);
    CPLErrorReset();
    for(int y=0;y<h;++y){
        if(y%32==0)tick(y*99/h);
        check(lut->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,1,idx.data(),w,1,GDT_Int32,0,0)==CE_None,"读取定位表失败");
        if(interpolate)for(int j:{1,2})
            check(offsets->GetRasterBand(j)->RasterIO(GF_Read,0,y,w,1,j==1?dx.data():dy.data(),w,1,GDT_Int16,0,0)==CE_None,"读取偏移表失败");
        for(int x=0;x<w;++x){
            if(idx[x]<0||idx[x]>rw*rh)
                throw std::runtime_error(QStringLiteral("雷达定位索引越界：第 %1 行第 %2 列，索引 %3，有效范围 1～%4（0 表示无效像元）。请核对定位表和解缠相位。")
                    .arg(y+1).arg(x+1).arg(idx[x]).arg(rw*rh).toUtf8().constData());
            int k=idx[x]-1;row[x]=-9999;flags[x]=0;
            if(k<0||!good(k))continue;
            row[x]=phase[k];++valid;
            if(!interpolate)continue;
            const auto& cc=aux.front().data;
            int sx=dx[x]<0?-1:1,sy=dy[x]<0?-1:1;
            int u=k%rw+sx,v=k/rw+sy;
            if(!cc[k]){flags[x]=2;continue;}
            if(u<0||v<0||u>=rw||v>=rh){flags[x]=3;continue;}
            int a=k+sx,b=k+sy*rw,c=b+sx;
            if(!good(a)||!good(b)||!good(c)){flags[x]=4;continue;}
            if(!cc[a]||!cc[b]||!cc[c]){flags[x]=5;continue;}
            if(cc[k]!=cc[a]||cc[k]!=cc[b]||cc[k]!=cc[c]){flags[x]=6;continue;}
            flags[x]=1;
            double f=std::abs(int(dx[x]))/32768.,g=std::abs(int(dy[x]))/32768.;
            check(f<=.5&&g<=.5,"偏移超过半个像元");
            row[x]=float((1-g)*((1-f)*phase[k]+f*phase[a])+g*((1-f)*phase[b]+f*phase[c]));++blended;
        }
        if(interpolate){
            for(int x=0;x<w;++x){
                ++counts[flags[x]];
                diff[x]=-9999;
                if(!flags[x])continue;
                const double d=double(row[x])-phase[idx[x]-1];
                diff[x]=float(d);sum+=d;l1+=std::abs(d);l2+=d*d;
                double mag=std::abs(d);
                ++histogram[int(std::min(65536.,mag*10000))];
                if(peakIndex<0||mag>peak)peakIndex=y*w+x;
                overHalf+=mag>.5;overOne+=mag>1.;overTwo+=mag>2.;
                anomalous[y*w+x]=mag>1.;
                peak=std::max(peak,std::abs(d));overPi+=std::abs(d)>3.141592653589793;changed+=d!=0;
            }
            check(delta->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,diff.data(),w,1,GDT_Float32,0,0)==CE_None &&
                reason->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,flags.data(),w,1,GDT_Byte,0,0)==CE_None,"写入插值质量波段失败");
        }
        check(dst->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,row.data(),w,1,GDT_Float32,0,0)==CE_None,"写入相位失败");
        for(auto& a:aux){
            for(int x=0;x<w;++x)codes[x]=idx[x]?a.data[idx[x]-1]:0;
            check(a.dst->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,codes.data(),w,1,GDT_UInt32,0,0)==CE_None,"写入质量波段失败");
        }
    }
    dst.reset();aux.clear();delta.reset();reason.reset();
    check(valid&&CPLGetLastErrorType()<CE_Failure,"没有有效像元或成果写入不完整");
    QJsonObject comparison;
    if(interpolate){
        QJsonObject reasons;
        int i=0;
        for(QString key:QStringList{"invalid","bilinear","centerUnlabelled","edge","invalidNeighbour","unlabelledNeighbour","differentComponent"}){
            reasons[key]=counts[i++];
        }
        comparison={{"reference","bilinear minus nearest, all valid pixels"},{"reasonCounts",reasons},
            {"fallbackPixels",valid-blended},{"interpolatedPercent",100.*blended/valid},{"changedPixels",changed},
            {"biasRad",sum/valid},{"maeRad",l1/valid},{"rmseRad",std::sqrt(l2/valid)},{"maxAbsRad",peak},{"overPi",overPi}};
        for(double pc:{50.,90.,95.,99.,99.9}){
            int target=int(std::ceil(valid*pc/100.));
            for(int bin=0;bin<=65536;++bin)if((target-=histogram[bin])<=0){
                comparison[pc==99.9?QString("p999Rad"):QString("p%1Rad").arg(int(pc))]=bin/10000.;break;
            }
        }
        comparison["histogramStepRad"]=.0001;comparison["histogramOverflow"]=histogram.back();
        comparison["overHalfRad"]=overHalf;comparison["overOneRad"]=overOne;comparison["overTwoRad"]=overTwo;
        comparison["maxRow1"]=peakIndex/w+1;comparison["maxColumn1"]=peakIndex%w+1;
        int largest=0,clusters=0;
        std::vector<int> queue;QJsonArray top;
        for(int i=0;i<w*h;i++)if(anomalous[i]){
            if(i%4096==0)tick(99);
            ++clusters;anomalous[i]=0;queue.clear();queue.push_back(i);
            int x0=i%w,x1=x0,y0=i/w,y1=y0;
            for(size_t j=0;j<queue.size();j++){
                int x=queue[j]%w,y=queue[j]/w;
                x0=std::min(x0,x);x1=std::max(x1,x);y0=std::min(y0,y);y1=std::max(y1,y);
                for(int v=std::max(y-1,0);v<=std::min(y+1,h-1);v++)
                    for(int u=std::max(x-1,0);u<=std::min(x+1,w-1);u++){
                        int k=v*w+u;if(anomalous[k]){anomalous[k]=0;queue.push_back(k);}
                    }
            }
            int n=int(queue.size());largest=std::max(largest,n);
            if(top.size()<20||n>top.last().toObject()["pixels"].toInt()){
                int k=0;while(k<top.size()&&top.at(k).toObject()["pixels"].toInt()>=n)++k;
                top.insert(k,QJsonObject{{"pixels",n},{"boundsColRow1",QJsonArray{x0+1,y0+1,x1+1,y1+1}}});
                if(top.size()>20)top.removeLast();
            }
        }
        comparison["clusterCount"]=clusters;comparison["largestCluster"]=largest;
        comparison["clusterRule"]="abs(delta)>1 rad, 8-connected";comparison["topClusters"]=top;
    }
    for(const auto& file:outputs){
        auto d=read(file);
        check(aligned(d.get()),"输出格网与父产品定位表不一致");
    }
    QJsonArray affine;
    for(double value:gt)affine.append(value);
    stage::publish(QDir(dir.path()),"geocoded","GeocodedPhase",fi.absoluteFilePath(),false,bands,
        {{"outputGrid",target},{"verifiedGridCount",int(outputs.size())},{"geoTransform",affine},{"pixelRegistration",point(lut.get())?"Point":"Area"},{"comparison",comparison},{"width",w},{"height",h},{"validPixels",valid},{"interpolatedPixels",blended},{"polarization",pol},
         {"geocodingModel",GeocodingParams::geometryModel},{"geolocationMode","parentRadarLookup"},
         {"phaseResampling",interpolate?"componentBilinear":"nearest"},{"qualityResampling","nearest"},
         {"fallbackResampling",interpolate?"nearest":"none"},{"fallbackPixels",interpolate?valid-blended:0},
         {"componentConstraint",interpolate},{"interpolationRequested",interpolate},{"interpolationApplied",blended>0},
         {"offsetFile",interpolate?offsetPath:QString()},
         {"targetEPSG",QString::fromUtf8(lut->GetSpatialRef()->GetAuthorityName(nullptr))=="EPSG"?
            QJsonValue(QString::fromUtf8(lut->GetSpatialRef()->GetAuthorityCode(nullptr)).toInt()):QJsonValue(QJsonValue::Null)},
         {"method",interpolate?"component bilinear + nearest fallback":"nearest"},{"qualityMethod","nearest"},
         {"radarLookup",lutPath},{"unit","rad"},{"crs",QString::fromUtf8(lut->GetProjectionRef())}});
    tick(100);dir.setAutoRemove(false);return dir.filePath("geocoded.qsar");
}
}
