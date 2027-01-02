#include "products/ProductDirectory.h"
#pragma once
#include <QTemporaryDir>
#include "products/Provenance.h"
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

    QJsonObject root{{"format","QSAR-1.0"},{"schemaVersion","2.0"},{"softwareVersion",INSAR_VERSION},
        {"productType",kind},{"sourceMaster",QFileInfo(source).dir().dirName()},
        {"sourceProduct",source},{"created",now},{"bands",bands},{"radar",radar},{"report",quality}};
    provenance::stamp(dir,root,kind,source,radar);
    if(report.value("sensor")=="ALOS1" && !radar){
        root["sensor"]="ALOS1";
        root["coordinateDomain"]="map";
        for(auto key:{"observation","unit"}) if(report.contains(key))root[key]=report.value(key);
    }
    if(kind=="GeocodedPhase"){
        QJsonObject context{{"version",1},{"role","calculation/output"},{"gridSource",report.value("gridSource").toString("parentRadarLookup")}};
        for(auto k:{"targetEPSG","crs","geoTransform","width","height","pixelRegistration","geolocationMode","geocodingModel"})
            if(report.contains(k))context[k]=report.value(k);
        report["spatialReference"]=context;
        for(auto dst:{&report,&root}){
            auto history=dst->value("processingHistory").toArray();
            auto last=history.last().toObject();
            for(auto key:{"spatialReference","geoTransform","crs","width","height","pixelRegistration","method","qualityMethod","geocodingModel","geolocationMode","phaseResampling","qualityResampling",
                    "fallbackResampling","componentConstraint","targetEPSG","offsetFile","interpolationRequested",
                    "interpolationApplied","validPixels","interpolatedPixels","fallbackPixels"}){
                last[key]=report.value(key);
                (*dst)[key]=report.value(key);
            }
            history.replace(history.size()-1,last);
            (*dst)["processingHistory"]=history;
        }
    }
    if((kind=="GeocodedPhase"||kind=="LOSDisplacement")&&report["outputGrid"].isObject()){
        auto grid=report["outputGrid"].toObject();
        auto context=report["spatialReference"].toObject();
        context["version"]=1;context["role"]="calculation/output";
        context["gridSource"]=kind=="GeocodedPhase"?report.value("gridSource").toString("parentRadarLookup"):"geocodedPhase";
        context["crs"]=grid["wkt"];
        context["targetEPSG"]=grid["epsg"].toInt()>0?grid.value("epsg"):QJsonValue(QJsonValue::Null);
        for(auto k:{"width","height","geoTransform","pixelRegistration","mode"})context[k]=grid.value(k);
        for(auto dst:{&root,&report}){
            (*dst)["outputGrid"]=grid;(*dst)["outputGridRole"]="map";
            (*dst)["spatialReference"]=context;
            for(auto k:{"width","height","geoTransform","pixelRegistration","crs","targetEPSG"}) (*dst)[k]=context.value(k);
            auto history=dst->value("processingHistory").toArray();
            auto last=history.last().toObject();last["spatialReference"]=context;
            history.replace(history.size()-1,last);(*dst)["processingHistory"]=history;
        }
    }
    save(dir.filePath(quality),report);
    save(dir.filePath(name+".qsar"),root);
}
// Export just the selected stage, never recursively copy directories from a manifest.
inline QString portable(QString product,QString dest){
    QFileInfo info(product);
    auto root=read(product);
    auto kind=info.completeBaseName();
    ensure(QStringList{"filtered","unwrapped","geocoded","displacement"}.contains(kind)&&root["format"].toString()=="QSAR-1.0","Unsupported product");
    auto quality=kind=="unwrapped"?QString("unwrap_quality.json"):kind+"_quality.json";
    auto report=read(info.dir().filePath(quality));
    auto bands=root["bands"].toArray();
    ensure(!bands.isEmpty()&&!report.isEmpty(),"Incomplete metadata");
    productdir::Run out(dest,"QSAR","09_COPY_"+kind,product);
    ensure(out.isValid(),"Cannot create destination");
    auto copy=[&](QFileInfo from){
        ensure(from.isFile()&&!from.isSymLink()&&QFile::copy(from.absoluteFilePath(),out.filePath(from.fileName()))&&
               QFileInfo(out.filePath(from.fileName())).size()==from.size(),from.absoluteFilePath());
    };
    for(auto b:bands){
        auto n=b.toObject()["file"].toString();
        ensure(n==QFileInfo(n).fileName()&&!n.contains(':')&&n.endsWith(".tif",Qt::CaseInsensitive),"Expected local TIFF");
        copy(QFileInfo(info.dir(),n));
    }
    for(auto obj:{&report,&root}){
        obj->remove("sourceRelative");obj->remove("sourceProductRelative");
        obj->insert("copiedFrom",info.absoluteFilePath());
    }
    if(!report["mapGrid"].toBool()&&!report["radarLookup"].toString().isEmpty()){
        auto lut=provenance::resolve(info.dir(),report,"radarLookup");
        ensure(lut.endsWith("_radar_index.tif"),"Unexpected lookup name");
        copy(QFileInfo(lut));
        report["radarLookupRelative"]=QFileInfo(lut).fileName();
        auto off=lut.left(lut.size()-9)+"offset.tif";
        if(QFileInfo::exists(off))copy(QFileInfo(off));
    }
    auto path=out.filePath(info.fileName());
    save(out.filePath(quality),report);save(path,root);out.setAutoRemove(false);return path;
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
    for(auto entry:selected.entryInfoList({"*.json","*.geojson","*.qsar","*.conf","*.log","*.csv"},QDir::Files|QDir::NoSymLinks)){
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
