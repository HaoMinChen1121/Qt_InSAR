#pragma once
#include "domain/spatial/CoordinateService.h"
#include <qgsproject.h>
#include <qgscoordinatetransform.h>

namespace spatial {
// Display only. Keep the project operation context and report degraded results.
inline Result displayPoint(const QgsCoordinateReferenceSystem& a,const QgsCoordinateReferenceSystem& b,
                           const QgsPointXY& p,const XY* geographic=nullptr){
    if(!a.isValid()||!b.isValid())return Result::fail(Failure::Reference,"坐标系无效");
    if(!XY{p.x(),p.y()}.finite())return Result::fail(Failure::Input,"输入坐标无效");
    try{
        QgsCoordinateTransform op(a,b,QgsProject::instance()->transformContext());
        if(!op.isValid())return Result::fail(Failure::Operation,"无法建立显示转换");
        const auto q=op.transform(p);
        XY point{q.x(),q.y()};
        if(!point.finite())return Result::fail(Failure::Transform,"转换结果无效");
        // Without an explicit geographic point the destination must be WGS84.
        if(!geographic && b.authid()!="EPSG:4326")return Result::fail(Failure::Input,"缺少经纬度检查点");
        XY ll=geographic?*geographic:point;
        if(!validDegrees(ll))return Result::fail(Failure::Input,"经纬度超限");
        QStringList warnings;
        if(op.fallbackOperationOccurred())warnings<<"使用备用转换";
        for(const auto& crs:{a,b}){
            auto box=crs.bounds();
            if(box.isNull())warnings<<"适用范围未知";
            else if(!inside(ll,box.xMinimum(),box.yMinimum(),box.xMaximum(),box.yMaximum()))
                warnings<<crs.authid()+" 超出适用范围";
        }
        warnings.removeDuplicates();
        return {point,Failure::Ok,warnings.join(" · ")};
    }catch(const QgsCsException& ex){
        return Result::fail(Failure::Transform,QStringLiteral("显示转换失败 ")+ex.what());
    }
}
}
