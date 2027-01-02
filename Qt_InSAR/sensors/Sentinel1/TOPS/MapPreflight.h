#pragma once
#include "sensors/Sentinel1/TOPS/S1Grid.h"
namespace s1ifg {
// Test actual height conversion on the target grid. A sparse sample cannot
// rule out a small overlap, so only reject proven disjoint extents or I/O errors.
inline QJsonObject heightPreflight(Map& map,const QString& path){
    if(!map.terrain)return {{"status","noDEM"}};
    auto src=openRaster(path);
    double gt[6],inv[6];
    check(src->GetSpatialRef()&&src->GetGeoTransform(gt)==CE_None&&GDALInvGeoTransform(gt,inv),"DEM 空间参考或仿射变换无效");
    OGRSpatialReference horizontal(*src->GetSpatialRef());
    check(horizontal.StripVertical()==OGRERR_NONE,"无法读取 DEM 水平坐标系");
    if(horizontal.IsSame(&map.crs)){
        double x0=1e100,x1=-1e100,y0=x0,y1=x1;
        for(int i:{0,map.w})for(int j:{0,map.h}){
            double x,y,c,r;
            GDALApplyGeoTransform(map.gt,i,j,&x,&y);
            GDALApplyGeoTransform(inv,x,y,&c,&r);
            x0=std::min(x0,c);x1=std::max(x1,c);y0=std::min(y0,r);y1=std::max(y1,r);
        }
        check(x1>0&&y1>0&&x0<src->GetRasterXSize()&&y0<src->GetRasterYSize(),"DEM 与输出格网无交集，请检查所选区域");
    }
    int usable=0;
    const int nx=std::min(13,map.w),ny=std::min(13,map.h);
    for(int j=0;j<ny;++j)for(int i=0;i<nx;++i){
        double x,y,z;
        map.center(int((i+.5)*map.w/nx),int((j+.5)*map.h/ny),x,y);
        if(map.terrain->mapHeight(x,y,z)&&std::isfinite(z))++usable;
    }
    check(!map.terrain->failed(),"DEM 或改正格网抽检读取失败");
    const auto info=map.terrain->report();
    return {{"status",usable==nx*ny?"sampled":usable?"partial":"inconclusive"},
        {"scope","outputGridCentres"},{"samples",nx*ny},{"usable",usable},
        {"verticalDatum",info["verticalDatum"]},{"conversion",info["conversion"]},
        {"metresPerUnit",info["metresPerUnit"]},{"verticalDecision",info["verticalDecision"]}};
}
}
