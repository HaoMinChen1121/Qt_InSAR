#pragma once
#include "domain/BurstOverlap.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>

namespace burstOverlap {
inline QJsonArray pairs(QDir dir,QJsonArray rows){
    QJsonArray out;
    QJsonObject prev,a;
    for(auto row:rows){
        auto curr=row.toObject();auto name=curr["metadata"].toString();
        QJsonObject b;
        QFile f(dir.filePath(name));
        if(name==QFileInfo(name).fileName()&&name.endsWith(".json")&&f.open(QIODevice::ReadOnly))
            b=QJsonDocument::fromJson(f.readAll()).object();
        if(!prev.isEmpty())out.append(measure(prev,curr,a,b));
        prev=curr;a=b;
    }
    return out;
}
}
