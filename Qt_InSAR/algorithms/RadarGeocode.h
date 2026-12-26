#pragma once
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
inline QString run(const QString& path,const std::function<void(int)>& tick,bool interpolate=false){
    auto check=[](bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);};
    GDALAllRegister();
    QFileInfo fi(path);
    QFile report(fi.dir().filePath("unwrap_quality.json"));
    check(report.open(QIODevice::ReadOnly),"Missing unwrap_quality.json");
    auto q=QJsonDocument::fromJson(report.readAll()).object();
    check(q["mapGrid"].isBool() && !q["mapGrid"].toBool() && q["output"].toString()==fi.fileName(),
          "Select the radar-grid unwrapped phase");
    auto lutPath=q["radarLookup"].toString();
    check(!lutPath.isEmpty() && QFileInfo(lutPath).isFile(),"Missing parent radar lookup");
    using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
    auto read=[](QString f){return DS(static_cast<GDALDataset*>(GDALOpen(f.toUtf8().constData(),GA_ReadOnly)),GDALClose);};
    auto src=read(path),lut=read(lutPath);
    check(src && lut && src->GetRasterCount()==1 && lut->GetRasterCount()==1 &&
          src->GetRasterBand(1)->GetRasterDataType()==GDT_Float32 && !src->GetSpatialRef() &&
          lut->GetRasterBand(1)->GetRasterDataType()==GDT_Int32 && lut->GetSpatialRef(),"Invalid radar product");
    int w=lut->GetRasterXSize(),h=lut->GetRasterYSize(),rw=src->GetRasterXSize(),rh=src->GetRasterYSize();
    double gt[6];
    check(qint64(rw)*rh<=100000000 && qint64(w)*h<=85000000 &&
          QString::fromUtf8(lut->GetMetadataItem("RADAR_SHAPE"))==QString("%1x%2").arg(rw).arg(rh) &&
          lut->GetGeoTransform(gt)==CE_None,"Lookup dimensions or georeferencing mismatch");
    std::vector<float> phase(rw*rh);
    check(src->GetRasterBand(1)->RasterIO(GF_Read,0,0,rw,rh,phase.data(),rw,rh,GDT_Float32,0,0)==CE_None,"Phase read failed");
    QTemporaryDir dir(fi.absolutePath()+"/S1_GEO_XXXXXX");check(dir.isValid(),"Cannot create output folder");
    const QString pol=fi.fileName().section('_',1,1),prefix="S1_"+pol+"_";
    auto name=[&](QString suffix){return fi.dir().filePath(prefix+suffix+".tif");};
    auto offsetPath=lutPath;
    offsetPath.replace("_radar_index.tif","_radar_offset.tif");
    DS offsets(nullptr,GDALClose);
    if(interpolate){
        offsets=read(offsetPath);
        double t[6];
        check(offsets&&offsets->GetRasterCount()==2&&offsets->GetRasterXSize()==w&&offsets->GetRasterYSize()==h
              &&offsets->GetGeoTransform(t)==CE_None&&std::equal(gt,gt+6,t)
              &&offsets->GetSpatialRef()&&lut->GetSpatialRef()->IsSame(offsets->GetSpatialRef()),"Need matching V6.4.7 radar offsets or choose nearest");
    }
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");check(driver,"GTiff unavailable");
    auto output=[&](QString suffix,GDALDataType type){
        DS dst(driver->Create(dir.filePath(prefix+suffix+"_geo.tif").toUtf8(),w,h,1,type,nullptr),GDALClose);
        check(dst&&dst->SetSpatialRef(lut->GetSpatialRef())==CE_None&&dst->SetGeoTransform(gt)==CE_None,"Output grid failed");
        auto b=dst->GetRasterBand(1);
        check(b->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None,"NoData");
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
        check(d&&d->GetRasterXSize()==rw&&d->GetRasterYSize()==rh&&d->GetRasterCount()==1&&!d->GetSpatialRef(),"Invalid quality grid");
        bool labels=key=="conncomp"||key=="components";
        Aux a{key,std::vector<unsigned>(rw*rh),output(key,labels?GDT_UInt32:GDT_Byte)};
        check(d->GetRasterBand(1)->RasterIO(GF_Read,0,0,rw,rh,a.data.data(),rw,rh,GDT_UInt32,0,0)==CE_None,"Quality read failed");
        aux.push_back(std::move(a));add(key,key);
    }
    check(!interpolate||(!aux.empty()&&aux.front().key=="conncomp"),"Interpolation requires SNAPHU components");
    auto dst=output("unw_phase",GDT_Float32);
    int has=0;float nd=float(src->GetRasterBand(1)->GetNoDataValue(&has));
    auto good=[&](int k){return std::isfinite(phase[k])&&(!has||phase[k]!=nd)&&phase[k]!=-9999;};
    int valid=0,blended=0;
    std::vector<int> idx(w);std::vector<short> dx(w),dy(w);
    std::vector<float> row(w);std::vector<unsigned> codes(w);
    CPLErrorReset();
    for(int y=0;y<h;++y){
        if(y%32==0)tick(y*99/h);
        check(lut->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,1,idx.data(),w,1,GDT_Int32,0,0)==CE_None,"Lookup read failed");
        if(interpolate)for(int j:{1,2})
            check(offsets->GetRasterBand(j)->RasterIO(GF_Read,0,y,w,1,j==1?dx.data():dy.data(),w,1,GDT_Int16,0,0)==CE_None,"Offset read failed");
        for(int x=0;x<w;++x){
            check(idx[x]>=0&&idx[x]<=rw*rh,"Lookup out of bounds");
            int k=idx[x]-1;row[x]=-9999;
            if(k<0||!good(k))continue;
            row[x]=phase[k];++valid;
            if(!interpolate)continue;
            const auto& cc=aux.front().data;
            int sx=dx[x]<0?-1:1,sy=dy[x]<0?-1:1;
            int u=k%rw+sx,v=k/rw+sy;
            if(!cc[k]||u<0||v<0||u>=rw||v>=rh)continue;
            int a=k+sx,b=k+sy*rw,c=b+sx;
            if(cc[k]!=cc[a]||cc[k]!=cc[b]||cc[k]!=cc[c]||!good(a)||!good(b)||!good(c))continue;
            double f=std::abs(int(dx[x]))/32768.,g=std::abs(int(dy[x]))/32768.;
            check(f<=.5&&g<=.5,"Offset outside pixel");
            row[x]=float((1-g)*((1-f)*phase[k]+f*phase[a])+g*((1-f)*phase[b]+f*phase[c]));++blended;
        }
        check(dst->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,row.data(),w,1,GDT_Float32,0,0)==CE_None,"Cannot write phase");
        for(auto& a:aux){
            for(int x=0;x<w;++x)codes[x]=idx[x]?a.data[idx[x]-1]:0;
            check(a.dst->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,codes.data(),w,1,GDT_UInt32,0,0)==CE_None,"Cannot write quality");
        }
    }
    dst.reset();aux.clear();
    check(valid&&CPLGetLastErrorType()<CE_Failure,"Empty or incomplete output");
    stage::publish(QDir(dir.path()),"geocoded","GeocodedPhase",fi.absoluteFilePath(),false,bands,
        {{"width",w},{"height",h},{"validPixels",valid},{"interpolatedPixels",blended},{"polarization",pol},
         {"method",interpolate?"component bilinear + nearest fallback":"nearest"},{"qualityMethod","nearest"},
         {"radarLookup",lutPath},{"unit","rad"},{"crs",QString::fromUtf8(lut->GetProjectionRef())}});
    tick(100);dir.setAutoRemove(false);return dir.filePath("geocoded.qsar");
}
}
