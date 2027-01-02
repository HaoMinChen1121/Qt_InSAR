#pragma once
#include "domain/spatial/PixelGrid.h"
#include "products/Stage.h"

namespace spatial {
// Validate the original target against a reopened map raster. Radar samples
// retain their own dimensions and must never be assigned this map transform.
inline QJsonObject inheritedGrid(GDALDataset* ds,QJsonObject target){
    double gt[6];PixelGrid actual;
    stage::ensure(ds&&ds->GetSpatialRef()&&ds->GetGeoTransform(gt)==CE_None&&
                  actual.init(gt,ds->GetRasterXSize(),ds->GetRasterYSize()),"无法读取继承格网");
    const QString wkt=QString::fromUtf8(ds->GetProjectionRef());
    const QString reg=QString::fromUtf8(ds->GetMetadataItem("AREA_OR_POINT"))=="Point"?"Point":"Area";
    if(!target.isEmpty()){
        stage::ensure(target["width"].toInt()==actual.width&&target["height"].toInt()==actual.height,
                      "目标格网尺寸与父产品不符");
        const auto a=target["geoTransform"].toArray();
        stage::ensure(a.size()==6,"目标格网仿射参数不完整");
        double expected[6];
        for(int i=0;i<6;++i)expected[i]=a.at(i).toDouble(NAN);
        stage::ensure(actual.aligned(expected)&&target["pixelRegistration"].toString(reg)==reg,
                      "格网原点、分辨率、旋转或像元约定与父产品不符");
        stage::ensure(sameHorizontal(wkt,target["wkt"].toString()),"坐标系与父产品不符");
    }
    QJsonArray a;for(double v:gt)a.append(v);
    auto sr=ds->GetSpatialRef();
    int epsg=QString::fromUtf8(sr->GetAuthorityName(nullptr))=="EPSG"?
             QString::fromUtf8(sr->GetAuthorityCode(nullptr)).toInt():0;
    if(target["epsg"].toInt()>0&&target["epsg"].toInt()!=epsg){
        OGRSpatialReference requested;
        stage::ensure(requested.importFromEPSG(target["epsg"].toInt())==OGRERR_NONE,"父产品 EPSG 无效");
        requested.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        stage::ensure(sr->IsSame(&requested),"父产品 EPSG 与实测空间参考冲突");
        epsg=target["epsg"].toInt();
    }
    target["width"]=actual.width;target["height"]=actual.height;
    target["geoTransform"]=a;target["wkt"]=wkt;target["pixelRegistration"]=reg;
    target["epsg"]=epsg;
    if(!target.contains("mode"))target["mode"]="parentRaster";
    return target;
}
}
