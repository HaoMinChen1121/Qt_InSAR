#pragma once
#include "products/ProductReader.h"
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QVector>
#include <atomic>
#include <memory>

namespace qsarCatalog {
struct Entry {
    QString path,type,label,version,created,source,domain,report,operation,sensor;
    QStringList bands,missing,notes,outputs,history,unresolved;
    QVector<QStringList> inputs;
    QVector<int> upstream,downstream;
    bool ready()const{return notes.isEmpty()&&missing.isEmpty();}
    QString state()const{
        if(!notes.isEmpty())return notes.first();
        return missing.isEmpty()?QStringLiteral("引用齐全"):QString("缺失 %1 项").arg(missing.size());
    }
    QString details()const{
        QStringList lines{path,"类型  "+type,"空间域  "+domain,"源产品  "+source,"质量报告  "+report};
        if(!operation.isEmpty())lines<<"处理阶段  "+operation;
        if(!sensor.isEmpty())lines<<"卫星  "+sensor;
        lines+=notes;
        lines+=unresolved;
        for(const auto& f:missing)lines<<"缺失  "+f;
        lines+=bands;
        return lines.join("\n");
    }
};
inline Entry inspect(QString file){
    Entry e;
    QFileInfo info(file);
    e.path=info.canonicalFilePath();
    if(e.path.isEmpty())e.path=info.absoluteFilePath();
    QFile f(e.path);
    if(!info.isFile()||!f.open(QIODevice::ReadOnly)){e.notes<<"清单不可读";return e;}
    constexpr int limit=32*1024*1024;
    if(f.size()>limit){e.notes<<"清单超过 32 MiB";return e;}
    QJsonParseError error;
    auto doc=QJsonDocument::fromJson(f.read(limit+1),&error);
    if(!doc.isObject()){
        e.notes<<"清单格式错误"<<QString("字节 %1  %2").arg(error.offset).arg(error.errorString());
        return e;
    }
    auto o=doc.object();
    e.type=o["productType"].toString();
    static const QMap<QString,QString> names{
        {"GRDTerrainCorrected","RD 地形校正"},{"Terrain","地形"},{"GRDBackscatter","GRD 定标"},{"RegisteredSLC","配准 SLC"},
        {"BurstSLC","Burst 子集"},{"FilteredPhase","滤波相位"},
        {"Interferogram","干涉图"},{"UnwrappedPhase","解缠相位"},{"GeocodedPhase","地理编码"},
        {"NISAR_GUNW","NISAR GUNW"},{"NISAR_RUNW","NISAR RUNW"},{"NISAR_RIFG","NISAR RIFG"},{"LOSDisplacement","LOS 位移"},{"ASFDiagnostics","ASF 差异诊断"}};
    auto record=productdir::origin(e.path);
    const auto product=platform7::describeProduct(e.path,o,record);
    e.sensor=product.sensor;
    auto step=workflow::describe(record["stage"].toString(),e.type);
    if(step.code.isEmpty())step=workflow::describe({},e.type);
    e.operation=step.title;
    e.label=names.value(e.type,e.type);
    if(e.type.startsWith("ALOS1_")&&!workflow::describe({},e.type).code.isEmpty()){
        e.sensor="ALOS1";e.label="ALOS-1 · "+e.operation;
    }else if(!names.contains(e.type))e.notes<<"未支持的类型";
    bool grd=e.type=="GRDBackscatter",terrain=e.type=="Terrain";
    if(grd&&o["format"]!="QSAR-1.0")e.notes<<"后向散射格式不符";
    e.version=product.metadata.version;
    e.created=o["created"].toString();
    e.source=o["sourceProductRelative"].toString(o["sourcePath"].toString(o["sourceMaster"].toString()));
    if(e.source.isEmpty())e.source=product.metadata.source;
    e.domain=o["coordinateDomain"].toString(o["radar"].toBool()?"雷达":terrain?"地形格网":grd?"原始地距":"未声明");
    if(e.domain=="未声明"&&!product.domain.isEmpty())e.domain=product.domain;
    auto report=o["report"].toString();
    if(grd){
        auto filter=o["speckle"].toObject();
        report=filter.isEmpty()?"calibration_quality.json":"speckle_quality.json";
        if(!filter.isEmpty()){
            e.label="滤波 · "+filter["method"].toString();
            e.source=filter["parent"].toString(e.source);
        }
    }
    auto dir=QFileInfo(e.path).dir();
    if(!report.isEmpty())e.report=report+(QFileInfo(dir.filePath(report)).isFile()?"":"（未找到）");
    auto input=[&](QString relative,QString absolute){
        QStringList candidates;
        for(auto ref:{relative,absolute}){
            if(ref.trimmed().isEmpty())continue;
            auto path=QDir::cleanPath(dir.absoluteFilePath(QDir::fromNativeSeparators(ref)));
            if(!candidates.contains(path))candidates.append(path);
        }
        if(!candidates.isEmpty()&&!e.inputs.contains(candidates))e.inputs.append(candidates);
    };
    for(QString role:{"sourceProduct","source","master","secondary"}){
        QString key=(role=="master"||role=="secondary")?role+"Source":role;
        input(o[role+"Relative"].toString(),o[key].toString());
    }
    if(grd){
        auto filter=o["speckle"].toObject();
        if(!filter.isEmpty())input(filter["parentRelative"].toString(),filter["parent"].toString());
        else input({},o["sourcePath"].toString());
    }
    for(QString key:{"processingHistory","history"}){
        for(auto item:o[key].toArray()){
            auto event=item.toObject();
            if(event.isEmpty())continue;
            QStringList fields;
            for(QString field:{"created","time","stage","event","name","version","softwareVersion","domain","directory","source"}){
                auto value=event[field].toVariant().toString();
                if(!value.isEmpty())fields<<value;
            }
            if(!fields.isEmpty())e.history<<fields.join("  ·  ");
        }
    }
    if(grd&&e.history.isEmpty())e.history<<QString("%1  ·  %2  ·  %3").arg(e.created,e.label,e.version);
    QSet<QString> seen;
    auto check=[&](QString ref){
        if(ref.isEmpty()){if(!e.notes.contains("波段路径为空"))e.notes<<"波段路径为空";return;}
        auto path=QDir::cleanPath(dir.absoluteFilePath(ref));
        if(seen.contains(path))return;
        seen.insert(path);
        QFileInfo fi(path);
        if(!fi.isFile()||!fi.isReadable()||!fi.size())e.missing<<path;
    };
    if(terrain){
        auto raster=o["raster"].toString();
        check(raster);e.bands<<o["profile"].toObject()["kind"].toString()+"  "+raster;
        e.source=raster;
    }else for(auto v:o["bands"].toArray()){
        auto b=v.toObject();
        auto ref=b["file"].toString();
        check(ref);
        if(!ref.isEmpty())e.outputs<<QDir::cleanPath(dir.absoluteFilePath(ref));
        for(QString k:{"mask","ifg","coh","phase","flat","flat_phase","diff","diff_phase"})
            if(!b[k].toString().isEmpty())check(b[k].toString());
        e.bands<<QString("%1 %2 %3  %4 × %5  %6").arg(b["subSwath"].toString(),b["polarization"].toString(),
            b["layerType"].toString()).arg(b["width"].toInt()).arg(b["height"].toInt()).arg(ref);
    }
    if(e.bands.isEmpty())e.notes<<"无波段记录";
    return e;
}
struct Result {QVector<Entry> items;bool truncated=false;};
using Stop=std::shared_ptr<std::atomic_bool>;
inline QString pathKey(QString path){
    auto canonical=QFileInfo(path).canonicalFilePath();
    if(!canonical.isEmpty())path=canonical;
#ifdef Q_OS_WIN
    path=path.toCaseFolded();
#endif
    return path;
}
inline void link(Result& result,const Stop& stop){
    QMap<QString,QSet<int>> owners;
    for(int i=0;i<result.items.size();++i){
        if(stop->load())return;
        auto& e=result.items[i];
        e.upstream.clear();e.downstream.clear();e.unresolved.clear();
        owners[pathKey(e.path)].insert(i);
        for(auto file:e.outputs)if(QFileInfo(file).isFile())owners[pathKey(file)].insert(i);
    }
    for(int i=0;i<result.items.size();++i){
        if(stop->load())return;
        auto& e=result.items[i];
        for(const auto& refs:e.inputs){
            for(const auto& path:refs){
                auto matches=owners.value(pathKey(path));
                if(matches.isEmpty()){
                    bool found=QFileInfo::exists(path);
                    if(!found&&path!=refs.last())continue;
                    e.unresolved<<(found?"外部来源  ":"来源未找到  ")+path;
                }else if(matches.size()!=1)e.unresolved<<"来源归属不唯一  "+path;
                else{
                    int parent=*matches.cbegin();
                    if(parent==i)e.unresolved<<"清单自引用  "+path;
                    else if(!e.upstream.contains(parent)){
                        e.upstream.append(parent);
                        result.items[parent].downstream.append(i);
                    }
                }
                break;
            }
        }
        e.unresolved.removeDuplicates();
    }
}
inline Result scan(QString root,Stop stop){
    Result result;
    QDirIterator it(root,QStringList{"*.qsar"},QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
    while(!stop->load()&&it.hasNext()){
        if(result.items.size()>=5000){result.truncated=true;break;}
        result.items.append(inspect(it.next()));
    }
    link(result,stop);
    return result;
}
}
