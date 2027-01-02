#pragma once
#include <algorithm>
#include "domain/spatial/CoordinateService.h"
#include <stdexcept>

namespace spatial {
// Single WGS84 EPSG strip. Bounds are closed, so a scene touching an edge
// belongs to the strip containing its interior. Do not weight dense swaths.
struct UtmFootprint {
    double west=180,east=-180,south=90,north=-90;
    int count=0;
    void add(double lon,double lat){
        if(!std::isfinite(lon)||!std::isfinite(lat)||lon< -180||lon>180||lat< -90||lat>90)
            throw std::runtime_error("UTM 分带失败：定位网格经纬度无效");
        if(lat< -80||lat>84)
            throw std::runtime_error("超出 UTM 纬度范围（南纬 80° 至北纬 84°），需要极区投影");
        if(count){
            if((south<0&&lat>0)||(north>0&&lat<0))
                throw std::runtime_error("场景跨赤道，无法自动使用单一 UTM 半球");
            if(lon-west>180||east-lon>180)
                throw std::runtime_error("场景跨日期变更线或跨度异常，无法使用单一 UTM 分带");
        }
        west=std::min(west,lon);east=std::max(east,lon);
        south=std::min(south,lat);north=std::max(north,lat);++count;
    }
    int select()const{
        if(!count)throw std::runtime_error("缺少主影像定位网格");
        const int zone=std::clamp(int(std::floor(((west+east)*.5+180)/6))+1,1,60);
        if(west<zone*6-186||east>zone*6-180)
            throw std::runtime_error("场景跨越多个 EPSG UTM 分带，请分区处理或使用适合全景的投影");
        return (south<0?32700:32600)+zone;
    }
    QJsonObject report(int code)const{
        return {{"policy","single-WGS84-EPSG-strip"},{"epsg",code},{"points",count},
            {"west",west},{"east",east},{"south",south},{"north",north},
            {"centralMeridianDeg",6*(code%100)-183},{"outsideGridCenters","masked"}};
    }
};
}
