#pragma once
#include "Version.h"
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
        chain=QJsonDocument::fromJson(f.readAll()).object()["processingHistory"].toArray();
    chain.append(QJsonObject{{"stage",type},{"created",data["created"].toString()},{"version",INSAR_VERSION},
        {"source",source},{"domain",data["coordinateDomain"].toString()},{"directory",dir.dirName()}});
    data["processingHistory"]=chain;
}
}
