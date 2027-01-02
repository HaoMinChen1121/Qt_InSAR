#pragma once
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
namespace terrainBand {
inline QJsonObject read(QString path,QString manifest={}){
    QFileInfo fi(path);
    if(!fi.fileName().startsWith("RD_",Qt::CaseInsensitive)&&!fi.fileName().startsWith("RTC_")&&manifest.isEmpty())return {};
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
            for(auto k:{"polarization","layerType","dem","resampling","source","annotation","radiometricFlattening","geometryScope","geometryPassed","sceneGeometryPassed","diagnosticOnly","rasterMs","experimental","sharedGeometry","azimuthSeedLut","rtcMethod","rtcAlgorithm","inputLayerType","rangeGridMs","profilesWithGaps","rangeGridBytes","meshDiagnostics"})
                if(!b.contains(k))b[k]=o.value(k);
            b["metadata"]=name;
            return b;
        }
    }
    return {};
}
} // namespace terrainBand
