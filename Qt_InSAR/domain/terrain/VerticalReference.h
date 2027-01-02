#pragma once
#include "domain/terrain/TerrainProfile.h"
namespace terrain {
// Numeric input has already passed raster mask, scale and offset handling.
// Signed grids are in metres, in the convention N=h-H or zeta=h-Hnormal.
struct VerticalReference {
    static QString name(const QString& d){
        if(d=="ellipsoid")return "WGS 84 三维（EPSG:4979）";
        if(d=="EGM96")return "EGM96 正高（EPSG:5773）";
        if(d=="EGM2008")return "EGM2008 正高（EPSG:3855）";
        if(d=="normal")return "正常高（需核对区域基准）";
        return "未知，仅显示";
    }
    static QString rule(const QString& d){
        if(d=="ellipsoid")return "仅换算为米，禁止叠加改正格网";
        if(d=="normal")return "h = H正常 + ζ，ζ 为高程异常（米）";
        if(d=="EGM96"||d=="EGM2008")return "h = H + N，N 为大地水准面高（米）";
        return "基准未确认，禁止参与计算";
    }
    static QJsonObject context(const TerrainProfile& p){
        return {{"version",1},{"inputDatum",p.datum},{"metresPerUnit",p.metres},
            {"target3DEPSG",4979},{"gridBlocked",p.gridBlocked},
            {"inputVerticalEPSG",p.datum=="EGM96"?5773:p.datum=="EGM2008"?3855:0},
            {"signedGrid",p.datum=="normal"?"zeta":p.needsGrid()?"N":"none"},
            {"operation",p.json().value("conversion")}};
    }
    static bool tags(const QString& datum,QString model,QString type,QString direction){
        model=model.trimmed().toUpper();type=type.trimmed().toUpper();direction=direction.trimmed().toUpper();
        if(!model.isEmpty()&&model!=datum.toUpper())return false;
        if(!type.isEmpty()&&type!=(datum=="normal"?"ZETA":"N"))return false;
        return direction.isEmpty()||direction=="ADD"||direction=="H_TO_ELLIPSOID";
    }
    static bool convert(const TerrainProfile& p,double input,double offset,double& out,bool inverse=false){
        if(!p.ready()||!std::isfinite(input)||!std::isfinite(offset)||std::abs(offset)>200||
            (!p.needsGrid()&&offset!=0))return false;
        const double value=inverse?(input-offset)/p.metres:input*p.metres+offset;
        if(!std::isfinite(value))return false;
        out=value;return true;
    }
};
}
