#pragma once
#include "../dataaccess/annotation/S1Inventory.h"
#include "../services/registration/steps/TopsPairAudit.h"
#include <QJsonDocument>
#include <QFile>
namespace audit75 {
inline QJsonArray pairChecks(const QStringList& files){
    using Inventory=s1meta::Inventory;
    QJsonArray rows;
    QSet<QString> seen;
    QString source;
    auto add=[&](QString stage,QString status,QString detail,QJsonObject metrics=QJsonObject{}){
        seen.insert(stage);
        QJsonObject entry{{"stage",stage},{"status",status},{"detail",source+detail}};
        if(!metrics.isEmpty())entry["metrics"]=metrics;
        rows.append(entry);
    };
    QString slc="SLC 注释",orbit="轨道",base="基线",burst="Burst 覆盖",esd="ESD 接缝";
    QMap<QString,QSet<QString>> acquisitions;
    auto annotation=[&](QString path){
        auto raw=Inventory::bytes(path);
        Inventory::Summary info;
        if(!info.parse(raw)||info.kind!="product"){
            add(slc,"fail","无法读取完整 Sentinel-1 annotation "+QFileInfo(path).fileName());return;
        }
        auto id=info.identity;
        QString channel=id[3]+"/"+id[4]+"/"+id[2];
        if(id[1]!="SLC"){add(slc,"warn",channel+" 产品为 "+id[1]);return;}
        auto start=s1meta::SafePeriod::normalized(id[5]),end=s1meta::SafePeriod::normalized(id[6]);
        QXmlStreamReader xml(raw);
        int vectors=0,n=0,count=-1,lines=0,samples=0,width=0,height=0;
        bool ordered=true,sorted=true,invalidRows=false;
        int absent=0; qint64 supported=0;
        QString first,last,prev,pass;
        while(!xml.atEnd()){
            xml.readNext();if(!xml.isStartElement())continue;
            auto name=xml.name().toString();
            if(name=="pass")pass=xml.readElementText().trimmed();
            if(name=="numberOfLines")height=xml.readElementText().toInt();
            if(name=="numberOfSamples")width=xml.readElementText().toInt();
            if(name=="linesPerBurst")lines=xml.readElementText().toInt();
            if(name=="samplesPerBurst")samples=xml.readElementText().toInt();
            if(name=="burstList")count=xml.attributes().value("count").toString().toInt();
            if(name=="orbit"||name=="burst"){
                QString target=name=="orbit"?"time":"azimuthTime",t;
                QStringList left,right;
                while(xml.readNextStartElement()){
                    if(xml.name()==target)t=s1meta::SafePeriod::normalized(xml.readElementText());
                    else if(xml.name()=="firstValidSample")left=xml.readElementText().simplified().split(' ');
                    else if(xml.name()=="lastValidSample")right=xml.readElementText().simplified().split(' ');
                    else xml.skipCurrentElement();
                }
                if(name=="orbit"){
                    ordered=ordered&&!t.isEmpty()&&t>last;if(!vectors++)first=t;last=t;
                }else{
                    if(left.isEmpty()&&right.isEmpty())++absent;
                    else if(left.size()!=lines||right.size()!=lines)invalidRows=true;
                    else{
                        qint64 before=supported;
                        for(int j=0;j<lines;++j){
                            bool x,y;int l=left[j].toInt(&x),r=right[j].toInt(&y);
                            if(x&&y&&l==-1&&r==-1)continue;
                            if(!x||!y||l<0||r<l||r>=samples)invalidRows=true;
                            else supported+=r-l+1;
                        }
                        if(before==supported)invalidRows=true;
                    }
                    sorted=sorted&&!t.isEmpty()&&t>prev;prev=t;++n;}
            }
        }
        bool ok=!start.isEmpty()&&start<end&&width>0&&height>0&&!xml.hasError();
        add(slc,ok?"pass":"fail",channel+" "+id[5]+" 至 "+id[6],{{"width",width},{"height",height}});
        if(ok)acquisitions[id[0]+"/"+id[7]+"/"+id[8]].insert(channel+"/"+pass);
        add(orbit,!vectors?"missing":!ordered||first>start||last<end?"fail":vectors<8?"warn":"pass",
            channel+" 注释轨道时间覆盖与顺序，未复核外部轨道",{{"vectors",vectors},{"first",first},{"last",last}});
        if(id[3]=="IW"||id[3]=="EW"){
            add("Burst 有效区",invalidRows?"fail":absent?"missing":"pass",channel+" 逐行有效样本上下界",{{"validSamples",double(supported)},{"missingBursts",absent}});
            bool match=n>0&&sorted&&n==count&&lines>0&&width==samples&&qint64(n)*lines==height;
            add(burst,match?"pass":"fail",channel+" 检查条带尺寸、数量与时间顺序",{{"bursts",n},{"declared",count},{"linesPerBurst",lines}});
        }
    };
    auto arc=[&](QString role,QJsonObject a){
        if(a.contains("audit"))a=a["audit"].toObject();
        if(a.isEmpty()){add(orbit,"missing",role+"缺少轨道记录");return;}
        auto used=a["usedStates"].toInt(-1);
        bool ok=a["verified"].toBool()&&used>=8&&!a["type"].toString().isEmpty();
        add(orbit,used>=0&&used<8?"fail":!ok||a.contains("fallbackReason")?"warn":"pass",
            role+"轨道报告 "+a["type"].toString()+" "+a.value("fallbackReason").toString(),
            {{"verified",a["verified"]},{"usedStates",used},{"origin",a["origin"]}});
    };
    QSet<QString> visited;
    for(const QString& path:files){
        if(visited.contains(path))continue;
        visited.insert(path);
        QFileInfo fi(path);source=fi.fileName()+" · ";
        auto ext=fi.suffix().toLower();
        if(ext=="xml"){
            if(fi.fileName().startsWith("s1",Qt::CaseInsensitive)||Inventory::bytes(path).left(4096).contains("<adsHeader"))annotation(path);
            continue;
        }
        if(ext=="zip"||ext=="safe"||fi.isDir()){
            QString root=fi.isDir()?path:fi.absolutePath();
            if(ext=="zip"){
                root="/vsizip/"+path;
                QStringList roots;
                for(auto entry:Inventory::list(root)){
                    if(entry=="manifest.safe")roots<<root;
                    if(entry.endsWith(".SAFE",Qt::CaseInsensitive))roots<<root+"/"+entry;
                }
                if(roots.size()!=1){add(slc,"fail","压缩包中需要一个 SAFE 产品");continue;}
                root=roots.first();
            }
            int count=0;
            for(auto name:Inventory::list(root+"/annotation")){
                if(!name.endsWith(".xml",Qt::CaseInsensitive)||name.contains('/')||name.contains('\\'))continue;
                if(++count>64){add(slc,"warn","注释数量超过 64，未扫描剩余文件");break;}
                annotation(root+"/annotation/"+name);
            }
            if(!count)add(slc,"missing","缺少 SAFE 注释文件");
            continue;
        }
        if(ext!="json"&&ext!="qsar")continue;
        const auto o=QJsonDocument::fromJson(Inventory::bytes(path)).object();
        if(o.isEmpty()){
            if(fi.fileName()=="registration_quality.json"||fi.fileName()=="baseline_quality.json"||ext=="qsar")
                add("像对报告","fail","文件为空、过大或格式无效");
            continue;
        }
        auto meta=o["metadata"].toObject();
        auto arcs=meta["orbit"].toObject();
        if(!arcs.isEmpty()){
            arc("主",arcs["master"].toObject());arc("辅",arcs["slave"].toObject());
        }
        auto bl=meta["baseline"].toObject();if(bl.isEmpty())bl=o["baseline"].toObject();
        if(!bl.isEmpty())add(base,"warn","仅有基线摘要，需对照逐 Burst 诊断",bl);
        for(auto v:meta["tops"].toObject()["swaths"].toArray()){
            auto s=v.toObject();int n=s["bursts"].toArray().size();
            add(burst,n&&s["burstCount"].toInt()==n&&s["linesPerBurst"].toInt()>0?"pass":"warn",
                s["name"].toString()+" QSAR 数量与记录完整性",{{"bursts",n}});
        }
        if(o.contains("failedDiagnostics")||fi.fileName()=="baseline_quality.json"){
            auto ref=o["scene"].toObject();
            int bad=o["failedDiagnostics"].toInt(-1);
            auto swaths=o["swaths"].toArray();
            bool complete=!swaths.isEmpty()&&bad==0;
            for(auto sw:swaths){
                auto s=sw.toObject();auto arr=s["bursts"].toArray();
                complete=complete&&s["valid"].toBool()&&!arr.isEmpty()&&arr.size()==s["validBursts"].toInt();
                for(auto b:arr)complete=complete&&b.toObject()["valid"].toBool();
            }
            bool ok=ref["valid"].toBool()&&ref["perpendicularM"].isDouble()&&ref["parallelM"].isDouble();
            add(base,!ok?"fail":complete?"pass":"warn","整景零多普勒解及逐条带基线诊断",
                {{"scene",ref},{"failedDiagnostics",bad},{"swaths",swaths.size()}});
            for(QString role:{"master","slave"})arc(role,o[role].toObject()["orbit"].toObject());
        }
        if(o["productType"]!="RegistrationQuality"&&fi.fileName()!="registration_quality.json")continue;
        arc("主",o["masterOrbit"].toObject());arc("辅",o["slaveOrbit"].toObject());
        auto pairs=o["pairs"].toArray();
        if(pairs.isEmpty())add(esd,"missing","报告缺少配准通道");
        for(auto v:pairs){
            const auto p=v.toObject();
            auto channel=p["subSwath"].toString()+"/"+p["polarization"].toString();
            int n=p["perBurstRmse"].toArray().size(),verified=p["verifiedBursts"].toInt();
            add(burst,n&&n==verified?"pass":n?"warn":"missing",channel+" 配准抽检",
                {{"verifiedBursts",verified},{"reportedBursts",n}});
            auto geom=p["azimuthGeometry"].toObject();
            auto matches=geom["burstMatches"].toArray();
            // Audit the signed ANX residual separately from post-resampling pixel offsets.
            if(!matches.isEmpty()){
                double sum=0,sq=0,peak=0,jump=0,last=0;int seen76=0,worst=0;
                for(auto item:matches){
                    auto m=item.toObject();if(!m["valid"].toBool()||!m["residualSec"].isDouble())continue;
                    double ms=1000*m["residualSec"].toDouble();
                    if(seen76)jump=std::max(jump,std::abs(ms-last));
                    if(std::abs(ms)>peak){peak=std::abs(ms);worst=m["master"].toInt()+1;}
                    last=ms;sum+=ms;sq+=ms*ms;++seen76;
                }
                auto loop=p["esdLoop"].toObject();
                auto trends=p["offsetTrends"].toObject();
                QJsonArray gaps,weak,boundary,seamFlags;
                QSet<int> ids,checked;
                for(auto v:p["postBurstOffsets"].toArray()){
                    auto r=v.toObject();int id=r["burst"].toInt();ids.insert(id);
                    if(!r["azimuthAbsP95Px"].isDouble()||!r["rangeAbsP95Px"].isDouble())weak.append(id);
                }
                int expected=geom["masterBurstCount"].toInt();
                for(int i=1;i<=expected;i++)if(!ids.contains(i))gaps.append(i);
                for(auto v:p["postEsdSeams"].toArray()){
                    auto r=v.toObject();int id=r["seam"].toInt();checked.insert(id);
                    if(r["validBins"].toInt()<1||!r["absP95Rad"].isDouble()||r["absP95Rad"].toDouble()>=.6||r["circularStdRad"].toDouble()>=.5)seamFlags.append(id);
                }
                for(int i=1;i<expected;i++)if(!checked.contains(i))boundary.append(i);
                bool timing=loop["timingWarning"].toBool()||seen76!=expected;
                add("时序复核",timing?"warn":"pass",channel+" ANX 匹配与 ESD 时序",
                    {{"meanMs",sum/std::max(1,seen76)},{"rmsMs",std::sqrt(sq/std::max(1,seen76))},{"maxAbsMs",peak},
                     {"maxAdjacentMs",jump},{"peakBurst1",worst},{"timingWarning",loop["timingWarning"]},{"decision",loop["decision"]}});
                bool local=p["trendWarning"].toBool()||!seamFlags.isEmpty()||!boundary.isEmpty()||!weak.isEmpty()||!gaps.isEmpty();
                add("局部几何与边界",local?"warn":"pass",channel+" 缺报告 "+QString::number(gaps.size())+"，抽检不足 "+QString::number(weak.size()),
                    {{"missingBurstRows",gaps},{"weakBurstIds",weak},{"missingSeams",boundary},{"suspectSeams",seamFlags},
                    {"trends",trends},{"firstLastVerified",expected>0&&ids.contains(1)&&ids.contains(expected)&&!weak.contains(1)&&!weak.contains(expected)}});
            }
            auto method=geom["burstMatchMethod"].toString();
            bool consistent=matches.size()==geom["masterBurstCount"].toInt();
            int previous=-1;
            for(int i=0;i<matches.size();++i){
                auto m=matches.at(i).toObject();
                int j=m["slave"].toInt(-1);
                consistent=consistent&&m["master"].toInt(-1)==i&&j>=0&&j<geom["slaveBurstCount"].toInt()
                    &&(!i||j==previous+1)&&m["valid"].toBool()&&m["residualSec"].isDouble()
                    &&std::abs(m["residualSec"].toDouble())<0.5;
                previous=j;
            }
            add("Burst 匹配",matches.isEmpty()||method.isEmpty()?"missing":!consistent?"fail":
                method=="sequential_fallback"||method.startsWith("relative")?"warn":"pass",
                channel+" "+(method.isEmpty()?QString("无逐 Burst 匹配证据"):method),{{"matches",matches}});
            QJsonObject residuals;
            bool badResidual=false;
            for(QString k:{"offsetRmse","rangeRmse","aziRmse","polyRangeRmse","polyAziRmse","validRatio"}){
                if(!p[k].isDouble())continue;
                double x=p[k].toDouble();residuals[k]=x;
                if(x<0||(k=="validRatio"&&x>1))badResidual=true;
            }
            add("配准残差",badResidual?"fail":residuals.size()!=6?"missing":residuals["validRatio"].toDouble()==0?"warn":"pass",channel+" RMSE 与有效比例字段检查",residuals);
            auto status=p["validationStatus"].toString();
            int seams=p["verifiedSeams"].toInt();
            bool good=p.value("esdDone").toBool()&&status=="SAMPLED_SEAMS_OK"&&p["phaseStatus"]=="SAMPLED_SEAMS_OK"
                    &&seams>0&&seams==n-1&&!p["seamWarning"].toBool()&&!p["trendWarning"].toBool();
            bool fail=status=="CHECK_OUTPUT_IO"||status=="NOT_CONVERGED"||status=="CHECK_OFFSETS"||status=="POOR";
            add(esd,fail?"fail":good?"pass":p.contains("esdDone")?"warn":"missing",channel+" 配准判定 "+status,
                {{"esdDone",p["esdDone"]},{"verifiedSeams",seams},{"phaseStatus",p["phaseStatus"]},
                 {"esdMaxResidual",p["esdMaxResidual"]},{"postPhaseStdRad",p["postPhaseStdRad"]}});
        }
        for(auto v:tops::comparePolarizations(pairs)){
            auto x=v.toObject();auto suspect=x["sharedSuspectBursts"].toArray();
            if(!suspect.isEmpty())add(esd,"warn",x["subSwath"].toString()+" 双极化共同可疑接缝",{{"bursts",suspect}});
        }
    }
    source.clear();
    if(acquisitions.size()==2){
        auto channels=acquisitions.first();channels.intersect(acquisitions.last());
        add("SLC 像对",channels.isEmpty()?"fail":"pass","检查模式、条带、极化与轨向交集，未验证空间重叠",
            {{"common",QJsonArray::fromStringList(channels.values())}});
    }else if(!acquisitions.isEmpty())add("SLC 像对","warn","未提供恰好两景，未核对共同通道");
    for(const auto& stage:{slc,orbit,base,burst,esd})
        if(!seen.contains(stage))add(stage,"missing","未选取相应注释或质量报告");
    return rows;
}
}
