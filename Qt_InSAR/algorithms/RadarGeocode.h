#pragma once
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
inline QString run(const QString& path,const std::function<void(int)>& tick){
    auto check=[](bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);};
    GDALAllRegister();
    QFileInfo fi(path);
    QFile report(fi.dir().filePath("unwrap_quality.json"));
    check(report.open(QIODevice::ReadOnly),"Missing unwrap_quality.json");
    auto q=QJsonDocument::fromJson(report.readAll()).object();
    check(q["mapGrid"].isBool() && !q["mapGrid"].toBool() && q["output"].toString()==fi.fileName(),
          "Select the V6.3 radar-grid unwrapped phase");
    auto lutPath=q["radarLookup"].toString();
    check(!lutPath.isEmpty() && QFileInfo(lutPath).isFile(),"Missing V6.3 parent radar lookup");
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
    QTemporaryDir dir(fi.absolutePath()+"/map_XXXXXX");check(dir.isValid(),"Cannot create output folder");
    const auto out=dir.path()+"/"+fi.completeBaseName()+"_geo.tif";
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");check(driver,"GTiff unavailable");
    DS dst(driver->Create(out.toUtf8().constData(),w,h,1,GDT_Float32,nullptr),GDALClose);
    check(dst && dst->SetSpatialRef(lut->GetSpatialRef())==CE_None && dst->SetGeoTransform(gt)==CE_None,"Output grid failed");
    auto band=dst->GetRasterBand(1);
    check(band->SetNoDataValue(-9999)==CE_None && band->SetUnitType("rad")==CE_None,"Output metadata failed");
    dst->SetMetadataItem("RADAR_LOOKUP",lutPath.toUtf8().constData());
    std::vector<int> idx(w);std::vector<float> row(w);
    int valid=0;
    for(int y=0;y<h;++y){
        if(y%32==0)tick(y*100/h);
        check(lut->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,1,idx.data(),w,1,GDT_Int32,0,0)==CE_None,"Lookup read failed");
        for(int x=0;x<w;++x){
            int k=idx[x];check(k>=0 && k<=rw*rh,"Lookup out of bounds");
            row[x]=k && std::isfinite(phase[k-1])?phase[k-1]:-9999;
            if(row[x]!=-9999)++valid;
        }
        check(band->RasterIO(GF_Write,0,y,w,1,row.data(),w,1,GDT_Float32,0,0)==CE_None,"Cannot write map");
    }
    CPLErrorReset();dst.reset();
    check(valid && CPLGetLastErrorType()<CE_Failure,"Empty or incomplete output");
    tick(100);dir.setAutoRemove(false);return out;
}
}
