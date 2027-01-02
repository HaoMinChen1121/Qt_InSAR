#pragma once
#include "products/QsarCatalog.h"
#include <QCryptographicHash>
#include <QSaveFile>
#include <QUuid>
#include <gdal_priv.h>
#include <cmath>

namespace qsarCatalog {
struct Repair {
    QString path;
    QByteArray original;
    QJsonObject updated;
    QStringList changes,issues;
};
inline QByteArray manifestBytes(QString path){
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly)||f.size()>32*1024*1024)return {};
    auto bytes=f.readAll();
    return bytes.size()==f.size()?bytes:QByteArray();
}
inline QString digest(QString path,const Stop& stop){
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly))return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while(!f.atEnd()){
        if(stop->load())return {};
        auto chunk=f.read(1024*1024);
        if(chunk.isEmpty())return {};
        hash.addData(chunk);
    }
    return QString::fromLatin1(hash.result().toHex());
}
inline QString rasterCheck(QString path,QJsonObject expected,GDALDataType type,bool sampled){
    if(!QFileInfo(path).isFile())return "文件缺失";
    const char* allowed[]={"GTiff","VRT",nullptr};
    std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
        static_cast<GDALDataset*>(GDALOpenEx(path.toUtf8(),GDAL_OF_RASTER,allowed,nullptr,nullptr)),GDALClose);
    if(!ds||!ds->GetRasterCount())return "GDAL 无法读取 TIFF 或 VRT";
    int w=ds->GetRasterXSize(),h=ds->GetRasterYSize();
    if((expected["width"].toInt()>0&&w!=expected["width"].toInt())||
       (expected["height"].toInt()>0&&h!=expected["height"].toInt()))return "尺寸与清单不符";
    auto band=ds->GetRasterBand(1);
    if(type!=GDT_Unknown&&(ds->GetRasterCount()!=1||band->GetRasterDataType()!=type))return "波段数或类型不符";
    if(sampled){
        for(int y:{0,h/2,h-1})for(int x:{0,w/2,w-1}){
            double value[2]={};
            if(band->RasterIO(GF_Read,x,y,1,1,value,1,1,GDT_CFloat64,0,0)!=CE_None)return "抽样读取失败";
        }
    }
    return {};
}
inline Repair analyze(QString path,QString oldRoot,QString newRoot,Stop stop){
    Repair r;r.path=path;r.original=manifestBytes(path);
    auto o=QJsonDocument::fromJson(r.original).object();
    if(o.isEmpty()){r.issues<<"无法解析清单";return r;}
    auto entry=inspect(path);
    if(!entry.notes.isEmpty()){r.issues=entry.notes;return r;}
    auto dir=QFileInfo(path).dir();
    const bool grd=o["productType"]=="GRDBackscatter";
    bool moving=!oldRoot.isEmpty();
    oldRoot=QDir::cleanPath(QDir::fromNativeSeparators(oldRoot));
    QDir target(newRoot);
    auto resolve=[&](QString value){return QDir::cleanPath(dir.absoluteFilePath(QDir::fromNativeSeparators(value)));};
    auto mapPath=[&](QString path){
        if(!moving)return path;
        QString prefix=oldRoot.endsWith('/')?oldRoot:oldRoot+"/";
#ifdef Q_OS_WIN
        constexpr auto cs=Qt::CaseInsensitive;
#else
        constexpr auto cs=Qt::CaseSensitive;
#endif
        if(!path.startsWith(prefix,cs))return path;
        return QDir::cleanPath(target.absoluteFilePath(path.mid(prefix.size())));
    };
    auto check=[&](QJsonObject& obj,QString key,QJsonObject size,GDALDataType type,QString sha=QString()){
        if(stop->load())return;
        auto ref=obj[key].toString();
        if(ref.isEmpty()){r.issues<<"缺少 "+key;return;}
        auto before=resolve(ref),after=mapPath(before);
        if(moving&&before==after)return;
        if(grd&&(QFileInfo(after).canonicalPath()!=dir.canonicalPath()||QFileInfo(after).isSymLink())){
            r.issues<<"GRD 文件须与清单同目录  "+after;return;
        }
        auto error=rasterCheck(after,size,type,!moving);
        if(error.isEmpty()&&!sha.isEmpty()&&digest(after,stop).compare(sha,Qt::CaseInsensitive))error="SHA-256 不符";
        if(!error.isEmpty()){r.issues<<error+"  "+after;return;}
        if(moving){
            obj[key]=dir.relativeFilePath(after);
            r.changes<<key+"  "+before+"  →  "+after;
        }
    };
    if(o["productType"]=="Terrain"){
        check(o,"raster",o["grid"].toObject(),GDT_Unknown,o["sha256"].toString());
    }else{
        auto bands=o["bands"].toArray();
        if(bands.isEmpty())r.issues<<"无波段";
        for(int i=0;i<bands.size()&&!stop->load();++i){
            auto b=bands[i].toObject();
            check(b,"file",b,grd?GDT_Float32:GDT_Unknown);
            for(QString key:{"mask","ifg","coh","phase","flat","flat_phase","diff","diff_phase"})
                if(!b[key].toString().isEmpty())check(b,key,b,grd&&key=="mask"?GDT_Byte:GDT_Unknown);
            bands[i]=b;
        }
        o["bands"]=bands;
    }
    auto reference=[&](QJsonObject& obj,QString key,QString relative){
        auto ref=obj[key].toString(),rel=obj[relative].toString();
        if(ref.isEmpty()&&rel.isEmpty())return;
        auto before=resolve(ref.isEmpty()?rel:ref),after=mapPath(before);
        if(!rel.isEmpty()&&QFileInfo::exists(resolve(rel))){
            if(!moving)return;
            if(after!=before&&pathKey(after)!=pathKey(resolve(rel))){
                r.issues<<key+" 相对引用与映射目标冲突";return;
            }
        }
        if(moving&&before==after)return;
        if(!QFileInfo::exists(after)){r.issues<<key+" 来源未找到  "+after;return;}
        if(after.endsWith(".qsar",Qt::CaseInsensitive)&&
           (pathKey(after)==pathKey(path)||QJsonDocument::fromJson(manifestBytes(after)).object()["productType"].toString().isEmpty())){
            r.issues<<"无效上游清单  "+after;return;
        }
        if(moving){
            obj[key]=after;obj[relative]=dir.relativeFilePath(after);
            r.changes<<key+"  "+before+"  →  "+after;
        }
    };
    for(QString k:{"source","sourceProduct","sourcePath","radarLookup","master","secondary"})
        reference(o,k=="master"||k=="secondary"?k+"Source":k,k+"Relative");
    auto filter=o["speckle"].toObject();
    if(!filter.isEmpty()){reference(filter,"parent","parentRelative");o["speckle"]=filter;}
    auto report=o["report"].toString();
    if(grd&&report.isEmpty())report=filter.isEmpty()?"calibration_quality.json":"speckle_quality.json";
    if(!report.isEmpty()){
        auto before=resolve(report),after=mapPath(before);
        if(!moving||before!=after){
            if(QJsonDocument::fromJson(manifestBytes(after)).object().isEmpty())r.issues<<"质量报告缺失、过大或无效  "+after;
            else if(moving){o["report"]=dir.relativeFilePath(after);r.changes<<"报告  "+before+"  →  "+after;}
        }
    }
    r.updated=o;
    return r;
}
inline QString commitRepair(const Repair& r){
    if(!r.issues.isEmpty()||r.changes.isEmpty()||r.original.isEmpty())return "无可提交变更";
    if(QFileInfo(r.path).isSymLink()||manifestBytes(r.path)!=r.original)return "清单已变化，已跳过";
    QString backup=r.path+"."+QUuid::createUuid().toString(QUuid::WithoutBraces)+".bak";
    if(!QFile::copy(r.path,backup)||manifestBytes(backup)!=r.original)return "备份失败，未写入";
    QSaveFile f(r.path);
    auto bytes=QJsonDocument(r.updated).toJson();
    if(bytes.size()>32*1024*1024||!f.open(QIODevice::WriteOnly)||f.write(bytes)!=bytes.size()||
       manifestBytes(r.path)!=r.original||!f.commit())return "写入失败，备份  "+backup;
    return "已更新，备份  "+backup;
}
}
