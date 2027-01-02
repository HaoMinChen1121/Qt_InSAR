#pragma once
#include "../algorithms/AlosGeometry.h"

namespace alosui {
struct Spacing {
    double range=0, azimuth=0;
    double ratio() const {return range>0 ? azimuth/range : 1.;}
};
// Derive a local display metric at the centre of this radar window.
// No image resampling or change to pixel indices is performed here.
inline Spacing spacing(const QJsonObject& meta) {
    if(!meta["geometry"].isObject())return {};
    try {
        auto m=alosgeo::fromJson(meta["geometry"].toObject());
        int rx=meta["gridRangeLooks"].toInt(1),ay=meta["gridAzLooks"].toInt(1);
        double x=meta["col"].toInt()+.5*(meta["width"].toDouble()*rx-1);
        double y=meta["row"].toInt()+.5*(meta["height"].toDouble()*ay-1);
        auto point=[&](double i,double j){
            double lon,lat;
            alosgeo::require(m.ground(i,j,0,lon,lat),"无法计算地面采样间距");
            return alosgeo::xyz(lon,lat,0);
        };
        auto dx=(point(x+4,y)-point(x-4,y)).norm()/8.;
        auto dy=(point(x,y+4)-point(x,y-4)).norm()/8.;
        if(dx>0 && dy>0 && dy/dx>.01 && dy/dx<100)return {dx*rx,dy*ay};
    }catch(const std::exception&){}
    return {};
}
}
