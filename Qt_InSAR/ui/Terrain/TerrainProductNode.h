#pragma once
#include "domain/spatial/PixelGrid.h"
#include "dataaccess/terrain/TerrainReaderFactory.h"
#include <QTemporaryDir>
#include <QFile>
#include <QMap>

namespace terrain {
struct TerrainBand {
    QString id,label,path,uri;
    std::shared_ptr<QTemporaryDir> cache;
};
struct TerrainProductNode {
    QString id,caption,path,kind;
    QVector<TerrainBand> bands;
    QStringList documents,issues;
    static bool quality(const QString& path){return isTerrainQuality(path);}
    static bool rawBand(TerrainBand& band,const Metadata& m){
        QFile file(band.path);
        if(m.w!=3601||m.h!=3601||file.size()!=qint64(m.w)*m.h||!file.open(QIODevice::ReadOnly))return false;
        auto bytes=file.readAll();
        if(bytes.size()!=m.w*m.h)return false;
        band.cache=std::make_shared<QTemporaryDir>();
        if(!band.cache->isValid())return false;
        band.uri=band.cache->filePath("quality.tif");
        auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
        if(!driver)return false;
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> out(driver->Create(band.uri.toUtf8().constData(),m.w,m.h,1,GDT_Byte,nullptr),GDALClose);
        OGRSpatialReference s;
        auto grid=m;
        return out&&s.importFromEPSG(4326)==OGRERR_NONE&&out->SetSpatialRef(&s)==CE_None&&
            out->SetGeoTransform(grid.gt)==CE_None&&out->SetMetadataItem("AREA_OR_POINT","Point")==CE_None&&
            out->GetRasterBand(1)->RasterIO(GF_Write,0,0,m.w,m.h,bytes.data(),m.w,m.h,GDT_Byte,0,0)==CE_None;
    }
    void discover(const Identification& info,const Metadata& m){
        bands.clear();documents.clear();issues.clear();
        if(!info.matched())return;
        QDir root=QFileInfo(path).dir();
        if(info.reader=="Copernicus"&&root.dirName().toUpper()=="DEM")root.cdUp();
        QStringList files=info.assets;
        if(info.format=="HyP3 RTC"){
            auto name=QFileInfo(path).completeBaseName().chopped(4)+"_ls_map.tif";
            if(root.exists(name))files<<name;
        }
        const QMap<QString,QString> labels={{"HEM","高程误差"},{"EDM","编辑掩膜"},{"FLM","填充掩膜"},{"WBM","水体掩膜"},
            {"MSK","质量掩膜"},{"STK","叠加次数"},{"NUM","来源编码"},{"SWB","水体掩膜"},{"LS","叠掩与阴影"}};
        files.removeDuplicates();
        for(const auto& name:files){
            QFileInfo f(root.filePath(name));
            if(!f.isFile())continue;
            if(!quality(name)){documents<<f.absoluteFilePath();continue;}
            QString role=f.suffix().toUpper();
            bool raw=role=="NUM"||role=="SWB";
            if(!raw)role=f.completeBaseName().toUpper().endsWith("_LS_MAP")?"LS":f.completeBaseName().section('_',-1).toUpper();
            if(!labels.contains(role))continue;
            TerrainBand b;
            b.path=b.uri=f.absoluteFilePath();b.label=role+" · "+labels[role];
            if(raw&&(info.spec["spacingCode"]!="NASADEM_HGT"||!rawBand(b,m))){issues<<name;continue;}
            Raster r;
            spatial::PixelGrid grid;
            bool valid=r.open(b.uri)&&r.m.w==m.w&&r.m.h==m.h&&r.m.pixelConvention==m.pixelConvention&&
                r.m.referenceModel.declaration.epoch==m.referenceModel.declaration.epoch&&
                spatial::sameHorizontal(r.m.referenceModel.declaration.nativeWkt,m.referenceModel.declaration.nativeWkt)&&
                grid.init(m.gt,m.w,m.h)&&grid.aligned(r.m.gt);
            if(valid)bands<<b;
            else issues<<name;
        }
    }
};
}
