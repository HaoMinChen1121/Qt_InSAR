#pragma once
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QDir>
#include <array>

namespace terrain {
struct GeoidEntry {
    QString model,file,spacing;
    qint64 bytes;
    QByteArray digest;
    bool gtx;
    QString url()const{return gtx?QString():"https://cdn.proj.org/"+file;}
};
struct GeoidCatalog {
    static const std::array<GeoidEntry,3>& entries(){
        static const std::array<GeoidEntry,3> data{{
            {"EGM96","us_nga_egm96_15.tif","15′",2710815,"db493027562c9b004d7220fa881f5603adada4e1c5029b933fa7de4547b0e78d",false},
            {"EGM2008","us_nga_egm08_25.tif","2.5′",80585622,"4191d471eefebf24091b56dbc604353cb3b8cf8cc70e448bb9ae56a272bef17a",false},
            {"EGM96","egm96_15.gtx","15′",4153000,"c02a6eb70a7a78efebe5adf3ade626eb75390e170bb8b3f36136a2c28f5326a0",true}
        }};
        return data;
    }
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
