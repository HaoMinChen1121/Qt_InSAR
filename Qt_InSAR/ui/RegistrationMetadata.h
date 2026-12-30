#pragma once
#include <QTreeWidget>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>

namespace registrationMetadata {
inline QJsonObject read(const QString& name){
    QFile file(name);
    if(!file.open(QIODevice::ReadOnly)||file.size()>64*1024*1024)return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}
inline bool show(QTreeWidget* panel,const QString& raster,QString manifest){
    QFileInfo file(raster);
    if(!manifest.endsWith(".qsar",Qt::CaseInsensitive)){
        // Legacy standalone output: prefix_1of6_IW1_VV_reg.tif
        auto match=QRegularExpression("^(.+)_[0-9]+of[0-9]+_[^_]+_[^_]+_reg$",QRegularExpression::CaseInsensitiveOption)
            .match(file.completeBaseName());
        if(!match.hasMatch())return false;
        manifest=file.dir().filePath(match.captured(1)+".qsar");
    }
    auto root=read(manifest);
    if(root["productType"]!="RegisteredSLC")return false;
    auto dir=QFileInfo(manifest).dir();
    QJsonObject band;
    for(auto item:root["bands"].toArray()){
        auto row=item.toObject();
        if(QFileInfo(dir.absoluteFilePath(row["file"].toString()))==file){
            band=row;break;
        }
    }
    if(band.isEmpty())return false;
    panel->clear();
    QTreeWidgetItem* group=nullptr;
    auto section=[&](QString title){
        group=new QTreeWidgetItem(panel,QStringList{title});
        group->setFirstColumnSpanned(true);group->setExpanded(true);
        group->setBackground(0,QColor("#dbeaf4"));
    };
    auto add=[&](QString title,QJsonValue v){
        if(v.isNull()||v.isUndefined())return;
        QString text=v.isBool()?QString(v.toBool()?"是":"否"):v.toVariant().toString();
        if(text.isEmpty())return;
        auto child=new QTreeWidgetItem(group,QStringList{title,text});
        child->setToolTip(0,title);child->setToolTip(1,text);
    };
    section("影像配准 · RegisteredSLC");
    add("主影像",root["sourceMaster"]);add("辅影像",root["sourceSlave"]);
    add("生成时间",root["created"]);add("生成版本",root["softwareVersion"].toString(root["version"].toString()));
    add("清单",manifest);add("当前波段",file.fileName());
    add("子条带",band["subSwath"]);add("极化",band["polarization"]);
    add("列数",band["width"]);add("行数",band["height"]);add("Burst 数",band["burstCount"]);
    auto meta=root["metadata"].toObject();
    auto proc=meta["processing"].toObject()["registration"].toObject();
    section("配准参数");
    add("粗配准方法",proc["coarseMethod"].toString(root["coarseMethod"].toString()));
    add("粗配准窗口",proc["coarseWindowSize"]);add("精配准窗口",proc["fineWindowSize"]);
    add("相关阈值",proc["correlationThreshold"]);add("多项式阶数",proc["polynomialDegree"]);
    add("重采样",proc["resamplingMethod"].toString(root["resamplingMethod"].toString()));
    auto quality=meta["quality"].toObject();
    auto metrics=[&](QJsonObject obj){
        add("平均相关系数",obj["meanCorrelation"]);add("偏移 RMSE",obj["offsetRmse"]);
        add("有效比例",obj["validRatio"]);
    };
    if(!quality.isEmpty()){section("整景配准摘要");metrics(quality);}
    section("当前波段质量");
    auto name=root["report"].toString(quality["detailFile"].toString());
    if(name.isEmpty())name="registration_quality.json";
    add("报告",name);
    auto report=read(dir.absoluteFilePath(name));
    if(report.isEmpty()){add("状态","报告缺失或不可读");return true;}
    for(QString k:{"source","secondarySource"}){
        if(!root[k].toString().isEmpty()&&!report[k].toString().isEmpty()&&root[k]!=report[k]){
            add("状态","报告来源与清单不符");return true;
        }
    }
    QJsonObject pair;
    int hits=0;
    for(auto v:report["pairs"].toArray()){
        auto row=v.toObject();
        if(!band["subSwath"].toString().isEmpty()&&!band["polarization"].toString().isEmpty()&&
           row["subSwath"]==band["subSwath"]&&row["polarization"]==band["polarization"]){
            pair=row;++hits;
        }
    }
    if(hits!=1){add("状态",hits?"匹配记录不唯一":"未匹配当前子条带及极化");return true;}
    add("核验状态",pair["validationStatus"]);metrics(pair);
    add("距离向 RMSE",pair["rangeRmse"]);add("方位向 RMSE",pair["aziRmse"]);
    add("ESD 已执行",pair["esdDone"]);add("相位状态",pair["phaseStatus"]);
    add("重采样已执行",pair["resamplingDone"]);
    return true;
}
}
