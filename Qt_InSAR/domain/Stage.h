#pragma once
#include <QTemporaryDir>
#include "Provenance.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QDateTime>
#include <stdexcept>
#include <cpl_conv.h>
namespace stage {
inline void ensure(bool ok,const QString& text){
    if(!ok)throw std::runtime_error(text.toUtf8().constData());
}
inline QJsonObject read(QString path){
    QFile f(path); if(!f.open(QIODevice::ReadOnly))return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
inline void save(QString path,QJsonObject obj){
    QSaveFile f(path);auto bytes=QJsonDocument(obj).toJson();
    ensure(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),path);
}
inline QJsonObject band(QString file,QString pol,QString type,int w,int h,bool visible){
    return {{"subSwath","IW"},{"polarization",pol},{"file",file},{"layerType",type},
            {"width",w},{"height",h},{"defaultVisible",visible}};
}
inline void publish(QDir dir,QString name,QString kind,QString source,bool radar,QJsonArray bands,QJsonObject report){
    auto now=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QString quality=name=="unwrapped"?"unwrap_quality.json":name+"_quality.json";
    report["version"]=INSAR_VERSION;report["source"]=source;report["created"]=now;
    report["mapGrid"]=!radar;report["radar"]=radar;
    provenance::stamp(dir,report,kind,source,radar);
    save(dir.filePath(quality),report);
    QJsonObject root{{"format","QSAR-1.0"},{"schemaVersion","2.0"},{"softwareVersion",INSAR_VERSION},
        {"productType",kind},{"sourceMaster",QFileInfo(source).dir().dirName()},
        {"sourceProduct",source},{"created",now},{"bands",bands},{"radar",radar},{"report",quality}};
    provenance::stamp(dir,root,kind,source,radar);
    save(dir.filePath(name+".qsar"),root);
}
inline QString archive(QString product,QStringList additional={}){
    QStringList roots{QFileInfo(product).absolutePath()};
    for(const auto& p:additional)roots<<QFileInfo(p).absolutePath();
    roots.removeDuplicates();
    QDir dir=QFileInfo(product).absoluteDir();
    QTemporaryDir temp(dir.filePath(".export_XXXXXX"));
    ensure(temp.isValid(),"Cannot create report directory");
    QString path=temp.filePath("report.zip");
    void* z=CPLCreateZip(path.toUtf8(),nullptr);ensure(z,"Cannot create ZIP");
    int count=0;bool ok=true;
    for(int i=0;i<roots.size()&&ok;++i){
    QDir selected(roots[i]);
    auto prefix=roots.size()==1?QString():QString("%1_%2/").arg(i+1).arg(selected.dirName());
    for(auto entry:selected.entryInfoList({"*.json","*.qsar","*.conf","*.log","*.csv"},QDir::Files|QDir::NoSymLinks)){
        QFile f(entry.filePath());
        if(entry.size()>32*1024*1024||!f.open(QIODevice::ReadOnly)){ok=false;break;}
        auto data=f.readAll();
        if(data.size()!=entry.size()||CPLCreateFileInZip(z,(prefix+entry.fileName()).toUtf8(),nullptr)!=CE_None){ok=false;break;}
        auto err=CPLWriteFileInZip(z,data.constData(),data.size());
        if(CPLCloseFileInZip(z)!=CE_None||err!=CE_None){ok=false;break;}
        ++count;
    }
    }
    ensure(CPLCloseZip(z)==CE_None&&ok&&count,"Report export failed");
    auto dest=dir.filePath("QA_"+QDateTime::currentDateTimeUtc().toString("yyyyMMdd_HHmmss_zzz")+".zip");
    ensure(QFile::rename(path,dest),dest);return dest;
}
}
