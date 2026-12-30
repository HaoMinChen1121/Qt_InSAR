#pragma once
#include <QTreeWidget>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
namespace rdDisplay {
inline QJsonObject read(QString path,QString manifest={}){
    QFileInfo fi(path);
    if(!fi.fileName().startsWith("RD_",Qt::CaseInsensitive)&&manifest.isEmpty())return {};
    auto dir=fi.dir();
    if(!manifest.endsWith(".qsar",Qt::CaseInsensitive))manifest=dir.filePath("terrain_corrected.qsar");
    for(auto name:QStringList{manifest,dir.filePath("rd_quality.json")}){
        QFile f(name);
        if(!f.open(QIODevice::ReadOnly)||f.size()>64*1024*1024)continue;
        auto o=QJsonDocument::fromJson(f.readAll()).object();
        bool qs=name==manifest;
        if((qs&&o["productType"]!="GRDTerrainCorrected")||o["stage"]!="geometricTerrainCorrection"
            ||o["unit"]!="linear power"||!o["terrainCorrected"].toBool())continue;
        for(auto row:o.value(qs?"bands":"outputs").toArray()){
            auto b=row.toObject();
            if(QFileInfo(QFileInfo(name).dir().absoluteFilePath(b["file"].toString()))!=fi)continue;
            for(auto k:{"polarization","layerType","dem","resampling","source","annotation","radiometricFlattening","geometryScope","geometryPassed","sceneGeometryPassed","diagnosticOnly","rasterMs"})
                if(!b.contains(k))b[k]=o.value(k);
            b["metadata"]=name;
            return b;
        }
    }
    return {};
}
inline bool show(QTreeWidget* panel,QString path,QString manifest){
    auto b=read(path,manifest);
    if(b.isEmpty())return false;
    panel->clear();
    auto group=new QTreeWidgetItem(panel,QStringList{"RD 几何地形校正"});
    auto add=[&](QString key,QString value){
        auto item=new QTreeWidgetItem(group,QStringList{key,value});
        item->setToolTip(1,value);
    };
    if(b["diagnosticOnly"].toBool()||QFileInfo(path).fileName().startsWith("RD_TEST_"))add("仅供试算","几何核查未通过，禁止量测");
    if(b.contains("geometryScope"))add("核查范围",b["geometryScope"].toString());
    if(b.contains("geometryPassed"))add("当前范围几何",b["geometryPassed"].toBool()?"通过":"未通过");
    if(b.contains("sceneGeometryPassed"))add("整景几何",b["sceneGeometryPassed"].toBool()?"通过":"未通过");
    if(b.contains("rasterMs"))add("栅格处理（秒）",QString::number(b["rasterMs"].toDouble()/1000.0,'f',2));
    add("波段",b["polarization"].toString()+" · "+b["layerType"].toString());
    add("地图坐标系","EPSG:"+QString::number(b["epsg"].toInt()));
    add("存储单位","线性功率");
    add("RTC",b["radiometricFlattening"].toBool()?"是":"否");
    add("重采样",b["resampling"].toString());
    add("尺寸",QString("%1 × %2").arg(b["width"].toInt()).arg(b["height"].toInt()));
    auto counts=b["counts"].toObject();
    double n=b["width"].toDouble()*b["height"].toDouble();
    if(n>0&&counts.contains("valid"))add("有效率",QString::number(100*counts["valid"].toDouble()/n,'f',3)+"%");
    for(auto key:counts.keys())add(key,QString::number(counts[key].toDouble(),'f',0));
    for(auto key:{"dem","source","annotation","mask","metadata"})add(key,b[key].toString());
    group->setExpanded(true);
    return true;
}
}
