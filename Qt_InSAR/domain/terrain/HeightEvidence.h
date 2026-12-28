#pragma once
#include "TerrainProfile.h"
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QJsonArray>

namespace terrain {
// Product history and current vertical reference are independent of the source DEM.
struct HeightEvidence {
    QString family,source,scene;
    QStringList files,notes;
    QJsonObject digests;
    bool applied=false,ellipsoid=false,orthometric=false,negative=false,bad=false;
    static QString familyOf(const QFileInfo& f){
        const auto n=f.completeBaseName().toUpper();
        static const QRegularExpression hyp(R"(^S1[ABC]{1,2}_.*_(INT|RTC)[0-9]+_.*_DEM$)");
        auto match=hyp.match(n);
        if(match.hasMatch())return match.captured(1)=="INT"?"HyP3 InSAR":"HyP3 RTC";
        if(n.startsWith("AP_") && n.contains("_RT") && (n.endsWith(".DEM")||n.endsWith("_DEM")))return "ALOS PALSAR RTC";
        if(n.endsWith("_DEM")&&n.startsWith("S1")&&(n.contains("_INT")||n.contains("_RTC")))return "HyP3 候选";
        if((n.endsWith("_DEM")||n.endsWith(".DEM"))&&(n.startsWith("ASF_")||n.startsWith("HYP3_")))return "ASF";
        return {};
    }
    void field(QString key,QString value){
        key=key.toLower().remove(QRegularExpression("[ _-]"));
        auto v=value.simplified().left(200);
        if(v.isEmpty())return;
        auto t=v.toLower();
        if(key=="demsource"||key=="sourcedem"){
            if(!source.isEmpty()&&source.compare(v,Qt::CaseInsensitive)!=0)notes<<"来源记录不一致";
            else source=v;
        }else if(key=="geoidcorrection"||key=="geoidcorrectionapplied"){
            if(QStringList{"no","false","not applied","0","none"}.contains(t))negative=true;
            else if(QStringList{"yes","true","applied","1"}.contains(t))applied=true;
            else bad=true;
            notes<<"格网改正记录 "+v;
        }else if(key=="verticaldatum"||key=="heightreference"||key=="heighttype"){
            if(t.contains("ellipsoid")||t=="epsg:4979")ellipsoid=true;
            if(t.contains("orthometric")||t.contains("egm96")||t.contains("egm2008")||t=="epsg:5773"||t=="epsg:3855")orthometric=true;
            notes<<"高程声明 "+v;
        }
    }
    void read(const QString& path){
        QFileInfo f(path);
        family=familyOf(f);
        auto stem=f.completeBaseName();
        if(stem.endsWith("_dem",Qt::CaseInsensitive)||stem.endsWith(".dem",Qt::CaseInsensitive))stem.chop(4);
        scene=stem;
        if(family.isEmpty()&&stem==f.completeBaseName()&&stem.compare("dem",Qt::CaseInsensitive)!=0)return;
        for(auto name:QStringList{stem+".txt",stem+".README.md.txt",stem+".xml",f.fileName()+".xml"}){
            QFile file(f.dir().filePath(name));
            if(!file.exists())continue;
            files<<name;
            if(!file.open(QIODevice::ReadOnly)||file.size()>4194304){bad=true;continue;}
            auto bytes=file.read(4194305);
            if(bytes.size()!=file.size()){bad=true;continue;}
            digests.insert(name,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()));
            if(name.endsWith(".xml")){
                QXmlStreamReader xml(bytes);
                while(!xml.atEnd()){
                    xml.readNext();
                    if(xml.isDTD()){bad=true;break;}
                    if(!xml.isStartElement())continue;
                    auto k=xml.name().toString();
                    if(QStringList{"dem_source","demSource","geoidCorrection","geoid_correction","verticalDatum","vertical_datum","heightType"}.contains(k,Qt::CaseInsensitive))
                        field(k,xml.readElementText());
                }
                if(xml.hasError())bad=true;
            }else{
                static const QRegularExpression kv(R"(^\s*([^:=]{1,60})[:=]\s*(.+)$)");
                auto text=QString::fromUtf8(bytes);
                if(family.isEmpty()&&text.contains("HyP3",Qt::CaseInsensitive))family="HyP3";
                for(const auto& line:text.split('\n')){
                    auto a=kv.match(line);
                    if(a.hasMatch())field(a.captured(1),a.captured(2));
                }
            }
        }
    }
    bool protectedHeight()const{return !family.isEmpty()||applied||ellipsoid;}
    bool conflict()const{return (protectedHeight()&&orthometric)||(negative&&(applied||!family.isEmpty()))||bad;}
    QString history()const{
        if(conflict())return "记录冲突或元数据异常，仅显示";
        if(applied)return "元数据声明已改正，禁止重复改正";
        if(ellipsoid)return "已声明椭球高，禁止叠加格网";
        if(family=="HyP3 InSAR"||family=="HyP3 RTC")return "按 HyP3 规范推断已改正，需核实";
        if(!family.isEmpty())return "ASF 处理历史待核实，禁止叠加格网";
        if(orthometric)return "正高声明，需核实模型";
        return "第三方转换未核实";
    }
    bool allows(const TerrainProfile& p)const{
        if(p.datum=="unknown")return true;
        if(conflict())return false;
        if(protectedHeight())return p.datum=="ellipsoid"&&p.grid.isEmpty()&&p.metres==1;
        return true; // Legacy third-party grids retain explicit user overrides.
    }
    QJsonObject json()const{
        return {{"sidecarSha256",digests},{"family",family},{"sourceDEM",source},{"history",history()},{"gridBlocked",protectedHeight()||conflict()},
            {"files",QJsonArray::fromStringList(files)},{"records",QJsonArray::fromStringList(notes)}};
    }
};
}
