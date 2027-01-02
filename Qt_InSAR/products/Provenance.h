#pragma once
#include "core/Utilities/Version.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDateTime>
#include <QFile>
namespace provenance {
inline QString resolve(QDir here,const QJsonObject& data,QString key){
    const auto rel=data[key+"Relative"].toString();
    if(!rel.isEmpty()&&QDir::isRelativePath(rel)){
        const auto path=QDir::cleanPath(here.absoluteFilePath(rel));
        if(QFileInfo(path).isFile())return path;
    }
    return data[key].toString();
}
inline QStringList trace(QDir dir,QJsonObject data){
    QStringList seen;
    for(int i=0;i<10;++i){
        auto key=data["source"].toString().isEmpty()?"sourceProduct":"source";
        auto path=resolve(dir,data,key);if(path.isEmpty())break;
        QFileInfo info(path);
        if(seen.contains(path))break;
        if(!info.isFile()){seen<<QString("缺失 · ")+path;break;}
        seen<<path;
        dir=info.dir();
        if(path.endsWith("_unw_phase.tif"))path=dir.filePath("unwrap_quality.json");
        else if(!path.endsWith(".qsar",Qt::CaseInsensitive))break;
        QFile f(path);if(f.size()>8388608||!f.open(QIODevice::ReadOnly))break;
        data=QJsonDocument::fromJson(f.readAll()).object();
    }
    return seen;
}
inline void stamp(QDir dir,QJsonObject& data,QString type,QString source,bool radar){
    data["version"]=INSAR_VERSION;data["softwareVersion"]=INSAR_VERSION;
    data["productType"]=type;data["coordinateDomain"]=type=="Interferogram"?"mixed":radar?"radar":"map";
    if(!data.contains("created"))data["created"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    data["source"]=source;
    for(QString key:QStringList{"source","sourceProduct","radarLookup"}){
        auto path=data[key].toString();
        if(!path.isEmpty()&&QDir::isAbsolutePath(path)){
            auto rel=dir.relativeFilePath(path);
            if(QDir::isRelativePath(rel))data[key+"Relative"]=rel;
        }
    }
    auto parent=QFileInfo(source);
    QFile f(source.endsWith(".qsar",Qt::CaseInsensitive)?source:
        type=="GeocodedPhase"?parent.dir().filePath("unwrapped.qsar"):QString());
    QJsonArray chain;
    if(!f.fileName().isEmpty()&&f.size()<8388608&&f.open(QIODevice::ReadOnly))
    {
        auto up=QJsonDocument::fromJson(f.readAll()).object();
        chain=up["processingHistory"].toArray();
        if((type=="FilteredPhase"||type=="UnwrappedPhase")&&up["outputGrid"].isObject()){
            data["outputGrid"]=up["outputGrid"];
            data["outputGridRole"]=radar?"target":"map";
        }
        if(!data.contains("observation")&&up["observation"].isObject())data["observation"]=up["observation"];
    }
    chain.append(QJsonObject{{"stage",type},{"created",data["created"].toString()},{"version",INSAR_VERSION},
        {"source",source},{"domain",data["coordinateDomain"].toString()},{"directory",dir.dirName()}});
    data["processingHistory"]=chain;
}
}
