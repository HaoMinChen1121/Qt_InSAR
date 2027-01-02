#pragma once
#include "domain/terrain/GeoidModels.h"
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QDir>
#include <array>

namespace terrain {
struct GeoidCatalog : GeoidModels {
    static const GeoidEntry* identify(const QString& path){
        QFileInfo fi(path);
        if(!fi.isFile())return nullptr;
        for(const auto& e:entries()){
            if(fi.size()!=e.bytes)continue;
            QFile f(path);QCryptographicHash hash(QCryptographicHash::Sha256);
            if(f.open(QIODevice::ReadOnly)&&hash.addData(&f)&&hash.result().toHex()==e.digest)return &e;
        }
        return nullptr;
    }
    static bool external(const QString& path){
        return QFileInfo::exists(path+".aux.xml")||QFileInfo::exists(path+".msk")||QFileInfo::exists(path+".ovr");
    }
    static bool reserved(const QString& path){
        for(const auto& e:entries())if(QFileInfo(path).fileName().compare(e.file,Qt::CaseInsensitive)==0)return true;
        return false;
    }
    static QString key(const GeoidEntry& e){return "geoid6643/"+e.file;}
    static QString path(const GeoidEntry& e){
        return QSettings(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","GridLibrary").value(key(e)).toString();
    }
    static bool set(const GeoidEntry& e,const QString& file){
        QSettings s(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","GridLibrary");
        if(file.isEmpty())s.remove(key(e));
        else{
            const auto p=QFileInfo(file).canonicalFilePath();
            if(p.isEmpty()||external(p)||identify(p)!=&e)return false;
            s.setValue(key(e),p);
        }
        s.sync();return s.status()==QSettings::NoError;
    }
    static QString match(const QString& model,bool blocked){
        if(blocked)return {};
        for(const auto& e:entries()){
            if(e.model!=model)continue;
            auto p=path(e);
            if(!p.isEmpty()&&!external(p)&&identify(p)==&e)return p;
        }
        return {};
    }
};
}
