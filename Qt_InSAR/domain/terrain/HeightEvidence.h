#pragma once
#include "domain/terrain/TerrainProfile.h"
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QJsonArray>

namespace terrain {
// Product history and current vertical reference are independent of the source DEM.
struct HeightEvidence {
    QString family,source,scene,declaredModel;
    QStringList files,notes;
    QJsonObject digests;
    bool applied=false,ellipsoid=false,orthometric=false,negative=false,bad=false;
    QJsonObject details;
    bool completed=false;
    void parseScene(){
        static const QRegularExpression rtc(R"(^(S1[ABCD])_([A-Z0-9]+)_([0-9]{8}T[0-9]{6})_([DS][VH])([PRO])_(RTC[0-9]+)_G_([gs][pda][uw][nf][ec][dm])_([A-Z0-9]+)$)");
        auto m=rtc.match(scene);
        if(!m.hasMatch())return;
        auto code=m.captured(7);
        QStringList options;
        options<<(code[0]=='g'?"γ⁰":"σ⁰")<<(code[1]=='p'?"功率":code[1]=='d'?"分贝":"幅度")
            <<(code[2]=='u'?"无水体掩膜":"水体掩膜")<<(code[3]=='f'?"已滤波":"未滤波")
            <<(code[4]=='e'?"全幅":"裁剪")<<(code[5]=='m'?"DEM 匹配":"航位推算");
        details={{"平台 / 模式",m.captured(1)+" · "+m.captured(2)},{"获取时间 UTC",m.captured(3)},
            {"极化 / 轨道",m.captured(4)+" · "+(m.captured(5)=="P"?"精密":m.captured(5)=="R"?"恢复":"预测")},
            {"产品 ID",m.captured(8)},{"处理参数",code+" · "+options.join("、")},{"规格",m.captured(6)}};
    }
    void narrative(QString text,const QString& origin){
        text.remove(QRegularExpression("<[^>]{1,256}>"));
        text=text.simplified();
        static const QRegularExpression dem(R"((?:The DEM used for this product is |This DEM was generated from the Copernicus DEM )(GLO-30|GLO-90)\b)",QRegularExpression::CaseInsensitiveOption);
        auto m=dem.match(text);
        if(m.hasMatch()){
            auto value=m.captured(1).toUpper();
            if(!source.isEmpty()&&source!=value&&source.compare("copernicus",Qt::CaseInsensitive)!=0)bad=true;
            else source=value;
            notes<<origin+" 来源 "+value;
        }
        if(text.contains("source DEM has a geoid correction applied",Qt::CaseInsensitive)
           ||text.contains("A geoid correction is applied to the source DEM",Qt::CaseInsensitive)
           ||text.contains("dem_import utility is used to apply a geoid correction",Qt::CaseInsensitive)){
            applied=true;notes<<origin+" 声明已改正";
        }
        static const QRegularExpression versions(R"(hyp3_gamma plugin version ([0-9.]+) running GAMMA release ([0-9]{8}))");
        auto v=versions.match(text);
        if(v.hasMatch())details["处理软件"]="hyp3_gamma "+v.captured(1)+" · GAMMA "+v.captured(2);
        if(text.contains("16-bit signed integer version of the 32-bit float DEM"))details["交付精度"]="Float32 处理 → Int16 交付";
    }
    void parseLog(const QString& text){
        static const QRegularExpression output(R"(Output name\s*:\s*(\S+))");
        auto match=output.match(text);
        if(!match.hasMatch()||match.captured(1)!=scene){bad=true;notes<<"日志场景未匹配";return;}
        bool started=false,conversion=false,loaded=false;
        QString grid;
        for(const auto& line:text.split('\n')){
            if(line.contains("Parameters for this run:"))details["日志起始时间"]=line.left(22).trimmed();
            if(line.contains("Running command: dem_import ")){
                started=true;conversion=loaded=false;grid.clear();continue;
            }
            if(!started)continue;
            if(line.contains("transform geoid heights into ellipsoid heights"))conversion=true;
            if(line.contains("Proc: geoid file: "))grid=QFileInfo(line.section("geoid file: ",-1).trimmed()).fileName();
            if(line.contains("Proc: geoid data read,"))loaded=true;
            if(line.contains("Finished: dem_import ")){
                started=false;
                if(conversion&&loaded&&!grid.isEmpty()&&line.contains(grid)){
                    completed=applied=ellipsoid=true;
                    details["已用格网"]=grid;
                    details["转换方向"]="正高 → 椭球高";
                    notes<<"LOG · dem_import 已完成 · "+grid;
                }
            }
        }
    }
    static QString familyOf(const QFileInfo& f){
        const auto n=f.completeBaseName().toUpper();
        static const QRegularExpression hyp(R"(^S1[ABCD]{1,2}_.*_(INT|RTC)[0-9]+_.*_DEM$)");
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
        if(key=="processingdate/time" && family.startsWith("HyP3")){
            if(QDateTime::fromString(v,Qt::ISODate).isValid())details["处理时间"]=v;
        }else if(key=="demsource"||key=="sourcedem"){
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
            for(auto model:QStringList{"EGM96","EGM2008"}){
                if(t.contains(model,Qt::CaseInsensitive)||t==(model=="EGM96"?"epsg:5773":"epsg:3855")){
                    if(!declaredModel.isEmpty()&&declaredModel!=model)bad=true;
                    declaredModel=model;
                }
            }
            notes<<"高程声明 "+v;
        }
    }
    void read(const QString& path){
        QFileInfo f(path);
        family=familyOf(f);
        auto stem=f.completeBaseName();
        if(stem.endsWith("_dem",Qt::CaseInsensitive)||stem.endsWith(".dem",Qt::CaseInsensitive))stem.chop(4);
        scene=stem;parseScene();
        if(family.isEmpty()&&stem==f.completeBaseName()&&stem.compare("dem",Qt::CaseInsensitive)!=0)return;
        QStringList candidates{stem+".txt",stem+".README.md.txt",stem+".xml",f.fileName()+".xml"};
        if(family.startsWith("HyP3"))candidates<<stem+".log";
        for(auto name:candidates){
            QFile file(f.dir().filePath(name));
            if(!file.exists())continue;
            files<<name;
            if(!file.open(QIODevice::ReadOnly)||file.size()>4194304){bad=true;continue;}
            auto bytes=file.read(4194305);
            if(bytes.size()!=file.size()){bad=true;continue;}
            digests.insert(name,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()));
            if(name.endsWith(".log")){parseLog(QString::fromUtf8(bytes));continue;}
            if(name.endsWith(".xml")){
                QXmlStreamReader xml(bytes);
                while(!xml.atEnd()){
                    xml.readNext();
                    if(xml.isDTD()){bad=true;break;}
                    if(!xml.isStartElement())continue;
                    auto k=xml.name().toString();
                    if(family.startsWith("HyP3")&&(k=="idAbs"||k=="statement"||k=="envirDesc"||k=="pubDate")){
                        auto value=xml.readElementText(QXmlStreamReader::IncludeChildElements);
                        if(k=="pubDate")details["发布日期"]=value.trimmed();
                        else narrative(value,"XML");
                        continue;
                    }
                    if(QStringList{"dem_source","demSource","geoidCorrection","geoid_correction","verticalDatum","vertical_datum","heightType"}.contains(k,Qt::CaseInsensitive))
                        field(k,xml.readElementText());
                }
                if(xml.hasError())bad=true;
            }else{
                static const QRegularExpression kv(R"(^\s*([^:=]{1,60})[:=]\s*(.+)$)");
                auto text=QString::fromUtf8(bytes);
                if(family.isEmpty()&&text.contains("HyP3",Qt::CaseInsensitive))family="HyP3";
                if(family.startsWith("HyP3")&&name.endsWith(".README.md.txt"))narrative(text,"README");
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
        if(completed)return "日志确认已转椭球高，禁止重复改正";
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
        return {{"parser","6.6.2.6.1"},{"details",details},{"completed",completed},{"sidecarSha256",digests},{"family",family},{"sourceDEM",source},{"history",history()},{"gridBlocked",protectedHeight()||conflict()},
            {"files",QJsonArray::fromStringList(files)},{"records",QJsonArray::fromStringList(notes)}};
    }
};
}
