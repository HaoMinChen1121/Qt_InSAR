#pragma once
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
    QString path,type,label,version,created,source,domain,report;
    QStringList bands,missing,notes;
    bool ready()const{return notes.isEmpty()&&missing.isEmpty();}
    QString state()const{
        if(!notes.isEmpty())return notes.first();
        return missing.isEmpty()?QStringLiteral("引用齐全"):QString("缺失 %1 项").arg(missing.size());
    }
    QString details()const{
        QStringList lines{path,"类型  "+type,"空间域  "+domain,"源产品  "+source,"质量报告  "+report};
        lines+=notes;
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
        {"Terrain","地形"},{"GRDBackscatter","GRD 定标"},{"RegisteredSLC","配准 SLC"},
        {"BurstSLC","Burst 子集"},{"FilteredPhase","滤波相位"},
        {"Interferogram","干涉图"},{"UnwrappedPhase","解缠相位"},{"GeocodedPhase","地理编码"},
        {"LOSDisplacement","LOS 位移"},{"ASFDiagnostics","ASF 差异诊断"}};
    e.label=names.value(e.type,e.type);
    if(!names.contains(e.type))e.notes<<"未支持的类型";
    bool grd=e.type=="GRDBackscatter",terrain=e.type=="Terrain";
    if(grd&&o["format"]!="QSAR-1.0")e.notes<<"后向散射格式不符";
    e.version=o["softwareVersion"].toString(o["version"].toVariant().toString());
    e.created=o["created"].toString();
    e.source=o["sourceProductRelative"].toString(o["sourcePath"].toString(o["sourceMaster"].toString()));
    e.domain=o["coordinateDomain"].toString(o["radar"].toBool()?"雷达":terrain?"地形格网":grd?"原始地距":"未声明");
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
inline Result scan(QString root,Stop stop){
    Result result;
    QDirIterator it(root,QStringList{"*.qsar"},QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
    while(!stop->load()&&it.hasNext()){
        if(result.items.size()>=5000){result.truncated=true;break;}
        result.items.append(inspect(it.next()));
    }
    return result;
}
}
