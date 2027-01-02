#pragma once
#include "sensors/Sentinel1/PairAudit.h"
#include "services/Diagnostics/PhaseAudit.h"
#include "products/Provenance.h"
#include <QCryptographicHash>
namespace audit75 {
inline QJsonObject runAudit(QStringList requested){
    GDALAllRegister();
    QJsonArray rows,inventory;
    QStringList queue,inputs,products;
    QSet<QString> found;
    QMap<QString,QString> types,links;
    QMap<QString,qint64> times;
    double lambda=0;
    auto note=[&](QString stage,QString status,QString detail,QString file,QJsonObject metrics=QJsonObject{}){
        rows.append(QJsonObject{{"stage",stage},{"status",status},{"detail",detail},{"file",file},{"metrics",metrics}});
    };
    auto push=[&](QString path){
        QFileInfo f(path);
        QString id=f.exists()?f.canonicalFilePath():QDir::cleanPath(f.absoluteFilePath());
        if(!queue.contains(id))queue<<id;
        return id;
    };
    for(auto path:requested)if(!path.trimmed().isEmpty())push(path);
    for(int i=0;i<queue.size()&&i<128;++i){
        QString path=queue.at(i);
        QFileInfo fi(path);auto dir=fi.absoluteDir();
        if(!fi.isFile()||!fi.isReadable()){note("输入","missing","无法访问文件",path);continue;}
        QJsonObject item{{"path",path},{"bytes",QString::number(fi.size())},{"modifiedUTC",fi.lastModified().toUTC().toString(Qt::ISODateWithMs)}};
        auto ext=fi.suffix().toLower();
        if(ext!="qsar"&&ext!="json"){
            if(QStringList{"zip","safe","xml"}.contains(ext))inputs<<path;
            else note("输入","warn","不支持的输入类型",path);
            inventory.append(item);continue;
        }
        QFile f(path);
        if(fi.size()>64*1024*1024||!f.open(QIODevice::ReadOnly)){note("输入","fail","超出 64 MiB 或不可读",path);continue;}
        auto bytes=f.readAll();auto o=QJsonDocument::fromJson(bytes).object();
        if(o.isEmpty()){note("输入","fail","无效或空的 JSON 对象",path);continue;}
        inputs<<path;
        item["sha256"]=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
        for(QString k:{"productType","softwareVersion","created","source","sourceProduct","observation","report","processingHistory","version"})
            if(o.contains(k))item[k]=o[k];
        auto type=o["productType"].toString();
        auto obs=o["observation"].toObject();
        auto meta=o["metadata"].toObject();
        for(auto obj:{obs,meta["pair"].toObject()})for(QString key:{"masterTime","slaveTime"}){
            auto raw=obj[key].toString();if(raw.isEmpty())continue;
            auto t=QDateTime::fromString(raw,Qt::ISODate);
            if(!t.isValid()){note("像对","fail","无效时间 "+key,path);continue;}
            if(t.timeSpec()==Qt::LocalTime)t.setTimeSpec(Qt::UTC);
            auto ms=t.toMSecsSinceEpoch();
            if(times.contains(key)&&qAbs(times[key]-ms)>=1000)note("像对","fail","跨产品时间冲突 "+key,path);
            else times[key]=ms;
        }
        if(!obs.isEmpty()){
            double w=obs["wavelengthM"].toDouble(),hz=obs["frequencyHz"].toDouble();
            if(obs["order"]!="master*conj(slave)"||w<=0||(lambda>0&&qAbs(lambda-w)>1e-7)||(hz>0&&qAbs(w*hz-299792458.)>1000))
                note("相位约定","fail","复共轭顺序或波长不一致",path);
            if(w>0)lambda=w;
            if(!obs["flatEarthRemoved"].toBool()||!obs["topographicPhaseRemoved"].toBool())
                note("相位参考","fail","双景地形差分 LOS 要求移除平地与地形相位",path);
        }
        if(ext=="qsar"){
            types[path]=type;found.insert(type);
            auto bands=o["bands"].toArray();
            if(bands.isEmpty())note("产品","missing","没有波段清单",path);
            for(auto entry:bands){
                auto name=entry.toObject()["file"].toString();
                if(!name.isEmpty()&&!QFileInfo(dir.absoluteFilePath(name)).isFile())note("波段","missing",name,path);
            }
            auto src=provenance::resolve(dir,o,"source");
            if(src.isEmpty())src=provenance::resolve(dir,o,"sourceProduct");
            if(!src.isEmpty()){
                auto full=dir.absoluteFilePath(src);
                if(full.endsWith(".qsar",Qt::CaseInsensitive))links[path]=push(full);
                else if(full.endsWith(".tif",Qt::CaseInsensitive)){
                    if(!QFileInfo(full).isFile())note("上游","missing",full,path);
                    if(full.endsWith("_unw_phase.tif"))links[path]=push(QFileInfo(full).dir().filePath("unwrapped.qsar"));
                    else note("上游","warn","栅格来源需手工补充上游清单",path);
                }
            }
            if(links.contains(path))item["resolvedSource"]=links[path];
            if(type=="RegisteredSLC")push(dir.filePath("registration_quality.json"));
            if(dir.exists("baseline_quality.json"))push(dir.filePath("baseline_quality.json"));
            QString report=o["report"].toString(meta["quality"].toObject()["detailFile"].toString());
            if(type=="Interferogram"&&report.isEmpty())report="ifg_geometry.json";
            if(!report.isEmpty())push(dir.absoluteFilePath(report));
            if(report.isEmpty()||QFileInfo(dir.absoluteFilePath(report)).size()<=64*1024*1024)products<<path;
            if(type=="Interferogram"&&obs.isEmpty())note("相位参考","missing","缺少 observation",path);
        }
        inventory.append(item);
        if(ext=="json"&&o.contains("products"))for(auto e:o["products"].toArray()){
            auto p=e.toObject();auto checks=p["referenceChecks"].toObject();
            if(!p.contains("phaseReference")&&fi.fileName()!="ifg_geometry.json")continue;
            found.insert("referenceChecks");
            QString status="pass";
            for(QString key:{"flatBisection","topoBisection","flatInterpolation","topoInterpolation","flatRotation","topoRotation"}){
                auto c=checks[key].toObject();
                if(c["samples"].toInt()<=0)status="warn";
                else if(c["rmseRad"].toDouble(-1)<0||c["maxAbsRad"].toDouble(-1)<c["rmseRad"].toDouble()-1e-10)
                    note("相位参考","fail","残差统计不合法 "+key,path,c);
            }
            if(checks.isEmpty())status="missing";
            if(checks["validationOver003"].toInt()>0||checks["missingTests"].toInt()>0)status="warn";
            for(QString k:{"flatBisection","topoBisection","flatRotation","topoRotation"})
                if(checks[k].toObject()["maxAbsRad"].toDouble()>0.03)status="warn";
            if(p["phaseReference"]!="DEM"||p["validRadarCells"].toDouble()<=0||p["validMapPixels"].toDouble()<=0)status="fail";
            note("平地与地形",status,p["polarization"].toString()+" 参考面 "+p["phaseReference"].toString()+"，插值与旋转抽检",path,checks);
        }
    }
    if(queue.size()>128)note("溯源","fail","文件数超过 128，停止追踪",{});
    QMap<QString,QStringList> allowed={{"Interferogram",{"RegisteredSLC"}},{"FilteredPhase",{"Interferogram"}},{"UnwrappedPhase",{"Interferogram","FilteredPhase"}},{"GeocodedPhase",{"UnwrappedPhase"}},{"LOSDisplacement",{"GeocodedPhase"}}};
    for(auto path:types.keys())if(allowed.contains(types[path])){
        if(!links.contains(path))note("溯源","missing","未建立上游清单关联 "+types[path],path);
        else if(types.contains(links[path])&&!allowed[types[path]].contains(types[links[path]]))note("溯源","fail","上游类型冲突 "+types[links[path]],path);
    }
    for(QString key:{"RegisteredSLC","Interferogram","referenceChecks"})if(!found.contains(key))note("溯源","missing","缺少 "+key,{});
    if(times.size()!=2)note("像对","missing","主辅成像时刻不完整",{});
    else if(times["masterTime"]==times["slaveTime"])note("像对","fail","主辅时刻相同",{});
    else note("像对","pass","已记录的主辅时间检查完成",{});
    for(auto row:pairChecks(inputs))rows.append(row);
    for(auto row:phaseChecks(products))rows.append(row);
    QJsonObject counts;QString status="pass";
    for(auto r:rows){auto s=r.toObject()["status"].toString();counts[s]=counts[s].toInt()+1;}
    for(QString s:{"warn","missing","fail"})if(counts.contains(s))status=s;
    return {{"schema","InSAR-Audit/1"},{"softwareVersion",INSAR_VERSION},{"createdUTC",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"status",status},{"counts",counts},{"requested",QJsonArray::fromStringList(requested)},{"inventory",inventory},{"checks",rows}};
}
}
