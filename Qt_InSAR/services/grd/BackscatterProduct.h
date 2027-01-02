#include "products/ProductDirectory.h"
#pragma once
#include "services/grd/GrdProcess.h"
#include <gdal_utils.h>

namespace backscatter {
struct Band {
    QString pol,caption,path;
    QJsonObject data;
    bool mask=false;
};
struct Product {
    QString manifest,caption;
    QJsonObject metadata;
    QVector<Band> bands;
    static Product read(QString path){
        using grd::require;
        Product p;QFile file(path);
        require(file.open(QIODevice::ReadOnly)&&file.size()<=32*1024*1024,"无法读取定标清单");
        p.manifest=QFileInfo(path).canonicalFilePath();
        auto dir=QFileInfo(p.manifest).dir();
        auto root=QJsonDocument::fromJson(file.readAll()).object();
        require(root["productType"]=="GRDBackscatter"&&root["format"]=="QSAR-1.0","无效后向散射清单");
        p.metadata=root;
        auto src=root["sourceMaster"].toString();
        if(src=="manifest.safe")src=QFileInfo(root["sourcePath"].toString()).dir().dirName();
        auto date=QRegularExpression("([0-9]{8})T[0-9]{6}").match(src).captured(1);
        p.caption="定标 · "+(date.isEmpty()?dir.dirName():date+" · "+productdir::caption(dir));
        if(root.contains("speckle"))p.caption=root["speckle"].toObject()["method"].toString()+" · "+productdir::caption(dir);
        QSet<QString> seen;QMap<QString,QString> masks;
        auto resolve=[&](QString name,int w,int h,bool mask){
            require(QRegularExpression("^[a-zA-Z0-9_.-]+[.]tiff?$",QRegularExpression::CaseInsensitiveOption).match(name).hasMatch(),"非法波段文件名");
            QFileInfo fi(dir.filePath(name));
            require(fi.isFile()&&!fi.isSymLink()&&fi.canonicalPath()==dir.canonicalPath(),"文件缺失或不在成果目录 "+name);
            const char* drivers[]={"GTiff",nullptr};
            grd::Dataset ds(static_cast<GDALDataset*>(GDALOpenEx(fi.absoluteFilePath().toUtf8(),GDAL_OF_RASTER,drivers,nullptr,nullptr)),GDALClose);
            require(ds&&ds->GetRasterCount()==1&&ds->GetRasterXSize()==w&&ds->GetRasterYSize()==h&&
                ds->GetRasterBand(1)->GetRasterDataType()==(mask?GDT_Byte:GDT_Float32),"波段类型或格网尺寸不符 "+name);
            return fi.absoluteFilePath();
        };
        for(auto entry:root["bands"].toArray()){
            auto r=entry.toObject();if(r["unit"]=="dB")continue;
            QString pol=r["polarization"].toString(),type=r["layerType"].toString().section(' ',0,0);
            const QMap<QString,QString> labels={{"sigmaNought","Sigma⁰"},{"betaNought","Beta⁰"},{"gamma","Gamma⁰"}};
            require(!pol.isEmpty()&&r["unit"]=="1"&&labels.contains(type)&&!seen.contains(pol+type),"重复或未知波段");
            seen.insert(pol+type);
            int w=r["width"].toInt(),h=r["height"].toInt();
            auto raster=resolve(r["file"].toString(),w,h,false);
            p.bands.append(Band{pol,labels.value(type),raster,r,false});
            auto name=r["mask"].toString();
            if(!name.isEmpty()){
                if(masks.contains(pol))require(QFileInfo(masks[pol]).fileName()==name,"同极化掩膜冲突");
                else masks[pol]=resolve(name,w,h,true);
            }
        }
        require(!p.bands.isEmpty(),"缺少线性功率波段");
        for(auto it=masks.cbegin();it!=masks.cend();++it)
            p.bands.append(Band{it.key(),"有效像元掩膜",it.value(),{},true});
        return p;
    }
};
// A transient warp for visual inspection only. Do not assign a CRS to pixel coordinates.
inline QString mapPreview(const Band& b,QString folder){
    grd::Dataset src(static_cast<GDALDataset*>(GDALOpen(b.path.toUtf8(),GA_ReadOnly)),GDALClose);
    double gt[6];
    grd::require(src&&((src->GetGCPCount()>=3&&src->GetGCPSpatialRef())||
        (src->GetGeoTransform(gt)==CE_None&&src->GetSpatialRef())),"缺少有效定位点或空间参考，仅可查看原始行列");
    QString file=QDir(folder).filePath("GRD_preview_"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".vrt");
    // Limit transient previews to 2048 pixels on the long side. GDAL scales GCP pixel coordinates.
    int longest=std::max(src->GetRasterXSize(),src->GetRasterYSize());
    if(longest>2048){
        CPLStringList opt;
        opt.AddString("-outsize");
        for(int n:{src->GetRasterXSize(),src->GetRasterYSize()})
            opt.AddString(CPLSPrintf("%d",std::max(1,int(2048LL*n/longest))));
        opt.AddString("-r");opt.AddString("nearest");
        auto options=GDALTranslateOptionsNew(opt.List(),nullptr);
        grd::require(options,"无法初始化预览降采样");
        auto previewDataset=GDALTranslate((file+".tif").toUtf8(),src.get(),options,nullptr);
        GDALTranslateOptionsFree(options);
        grd::require(previewDataset,"无法创建降采样预览");
        src.reset(static_cast<GDALDataset*>(previewDataset));
    }
    CPLStringList args;
    for(auto s:{"-of","VRT","-t_srs","EPSG:4326","-r","near","-et","0"})args.AddString(s);
    auto opts=GDALWarpAppOptionsNew(args.List(),nullptr);
    grd::require(opts,"无法初始化地图预览");
    GDALDatasetH input=src.get();
    auto vrt=GDALWarp(file.toUtf8(),nullptr,1,&input,opts,nullptr);
    GDALWarpAppOptionsFree(opts);
    grd::require(vrt,"定位格网转换失败");
    GDALClose(vrt);return file;
}
}
