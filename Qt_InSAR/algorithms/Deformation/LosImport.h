#include "products/ProductDirectory.h"
#pragma once
#include "algorithms/Deformation/Los.h"
#include "algorithms/Deformation/LosProbe.h"
#include <atomic>
namespace losimport {
using stage::ensure;
struct Info {
    QString unit,positive;
    double gt[6]={};
};
inline QString unitCode(QString u){
    u=u.trimmed().toLower();
    if(QStringList{"mm","millimeter","millimeters","millimetre","millimetres","毫米"}.contains(u))return "mm";
    if(QStringList{"cm","centimeter","centimeters","centimetre","centimetres","厘米"}.contains(u))return "cm";
    if(QStringList{"m","meter","meters","metre","metres","米"}.contains(u))return "m";
    ensure(u.isEmpty()||u=="unknown","无法将声明单位转换成 LOS 位移，请检查是否为相位或速率数据。单位 "+u);
    return {};
}
inline los::DS openRaster(QString path,Info& info){
    los::DS ds(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
    double inv[6];
    ensure(ds&&QString::fromLatin1(ds->GetDriverName())=="GTiff"&&ds->GetRasterCount()==1&&
        ds->GetSpatialRef()&&(ds->GetSpatialRef()->IsProjected()||ds->GetSpatialRef()->IsGeographic())&&
        ds->GetGeoTransform(info.gt)==CE_None&&GDALInvGeoTransform(info.gt,inv),"需要具有水平坐标系及有效仿射变换的单波段 GeoTIFF");
    auto b=ds->GetRasterBand(1);
    ensure(!GDALDataTypeIsComplex(b->GetRasterDataType()),"不支持复数波段");
    info.unit=unitCode(QString::fromUtf8(b->GetUnitType()));
    for(auto obj:{static_cast<GDALMajorObject*>(ds.get()),static_cast<GDALMajorObject*>(b)}){
        for(auto key:{"LOS_UNIT","UNITTYPE","UNITS"}){
            auto u=unitCode(QString::fromUtf8(obj->GetMetadataItem(key)));
            if(u.isEmpty())continue;
            ensure(info.unit.isEmpty()||info.unit==u,"位移单位声明冲突");info.unit=u;
        }
        for(auto key:{"LOS_POSITIVE","POSITIVE","POSITIVE_DIRECTION"}){
            auto v=QString::fromUtf8(obj->GetMetadataItem(key)).trimmed().toLower().replace(' ','_');
            if(v.isEmpty())continue;
            if(v=="towards_satellite"||v=="toward")v="toward_satellite";
            if(v=="away")v="away_from_satellite";
            ensure(v=="toward_satellite"||v=="away_from_satellite","无法核实正方向声明 "+v);
            ensure(info.positive.isEmpty()||info.positive==v,"位移方向声明冲突");info.positive=v;
        }
    }
    return ds;
}
inline QString associated(const QString& file){
    QFileInfo fi(file);
    auto manifest=fi.dir().filePath("displacement.qsar");
    auto root=stage::read(manifest);
    if(root["productType"]!="LOSDisplacement")return {};
    for(auto item:root["bands"].toArray()){
        auto obj=item.toObject();
        auto name=obj["file"].toString();
        if(name==QFileInfo(name).fileName()&&fi==QFileInfo(fi.dir(),name)){
            ensure(obj["layerType"]=="displacement","所选文件是辅助波段，请选择主位移 TIFF 或 displacement.qsar");
            return manifest;
        }
    }
    return {};
}
inline void validate(const QString& path){
    QFileInfo fi(path);auto root=stage::read(path);
    ensure(fi.fileName().compare("displacement.qsar",Qt::CaseInsensitive)==0&&root["productType"]=="LOSDisplacement"&&!root["radar"].toBool(),
        "请选择已生成的 displacement.qsar。geocoded.qsar 请用「计算 LOS 位移」。");
    ensure(root["unit"].toString("mm")=="mm"&&root["positive"].toString("toward_satellite")=="toward_satellite","成果单位或正方向与 LOS 规范不符");
    for(auto item:root["bands"].toArray()){
        auto name=item.toObject()["file"].toString();
        ensure(name==QFileInfo(name).fileName()&&!name.contains(':')&&QFileInfo(fi.dir(),name).isFile(),
            "成果波段缺失或路径异常，请恢复完整目录，或通过「导入外部 LOS」选择主位移 TIFF。"+name);
    }
    auto report=stage::read(fi.dir().filePath("displacement_quality.json"));
    ensure(!report.isEmpty(),"缺少位移质量报告，请通过「导入外部 LOS」核实主位移 TIFF");
    losprobe::Product product(fi.dir());
    auto limit=report["limitMm"].toDouble();
    ensure(!root.contains("limitMm")||root["limitMm"].toDouble()==limit,"清单与质量报告色带范围不一致");
    ensure(limit>0&&std::isfinite(limit),"色带范围无效，请核实质量报告或单独导入位移 TIFF");
    for(auto v:root["bands"].toArray()){
        auto obj=v.toObject();
        if(obj["layerType"]!="displacement")continue;
        Info info;auto ds=openRaster(fi.dir().filePath(obj["file"].toString()),info);
        auto b=ds->GetRasterBand(1);
        ensure((info.unit.isEmpty()||info.unit=="mm")&&(info.positive.isEmpty()||info.positive=="toward_satellite")&&
            b->GetScale()==1&&b->GetOffset()==0,"主位移 TIFF 与清单的单位、方向或缩放设置冲突");
    }
}
// Create an independent map product. Never synthesize quality grades or a reference point.
inline QString convert(QString file,QString parent,QString unit,QString positive,const std::atomic_bool& stop){
    Info info;auto ds=openRaster(file,info);
    ensure((unit=="mm"||unit=="cm"||unit=="m")&&(info.unit.isEmpty()||info.unit==unit),"请核实输入单位");
    ensure((positive=="toward_satellite"||positive=="away_from_satellite")&&(info.positive.isEmpty()||info.positive==positive),"请核实输入正方向");
    const double factor=(unit=="mm"?1.:unit=="cm"?10.:1000.)*(positive=="toward_satellite"?1.:-1.);
    productdir::Run dir(parent,"LOS","00_IMPORT",file);
    ensure(dir.isValid(),"无法创建成果目录");
    QString name="external_los_disp_mm.tif";
    int w=ds->GetRasterXSize(),h=ds->GetRasterYSize();
    auto src=ds->GetRasterBand(1);
    double scale=src->GetScale(),offset=src->GetOffset();
    int has=0;double nd=src->GetNoDataValue(&has);
    ensure(std::isfinite(scale)&&scale!=0&&std::isfinite(offset),"源波段缩放参数无效");
    const char* opts[]={"TILED=YES","COMPRESS=DEFLATE","BIGTIFF=IF_SAFER",nullptr};
    los::DS out(ds->GetDriver()->Create(dir.filePath(name).toUtf8(),w,h,1,GDT_Float64,const_cast<char**>(opts)),GDALClose);
    ensure(out&&out->SetSpatialRef(ds->GetSpatialRef())==CE_None&&out->SetGeoTransform(info.gt)==CE_None,"无法创建标准位移 TIFF");
    auto dst=out->GetRasterBand(1);
    ensure(dst->SetUnitType("mm")==CE_None&&dst->SetNoDataValue(NAN)==CE_None&&out->SetMetadataItem("LOS_POSITIVE","toward_satellite")==CE_None,"无法写入单位或方向");
    los::V row(w),sample;std::vector<unsigned char> mask(w);
    qint64 n=0,step=1;
    for(int y=0;y<h;++y){
        ensure(!stop.load(),"已取消导入");
        ensure(src->RasterIO(GF_Read,0,y,w,1,row.data(),w,1,GDT_Float64,0,0)==CE_None&&
               src->GetMaskBand()->RasterIO(GF_Read,0,y,w,1,mask.data(),w,1,GDT_Byte,0,0)==CE_None,"源栅格读取失败");
        for(int x=0;x<w;++x){
            auto& a=row[x];
            if(!mask[x]||!std::isfinite(a)||(has&&a==nd)){a=NAN;continue;}
            a=(a*scale+offset)*factor;ensure(std::isfinite(a),"位移换算溢出");
            if(n++%step==0)sample.push_back(std::abs(a));
            if(sample.size()==262144){
                for(size_t i=0;i<sample.size()/2;++i)sample[i]=sample[2*i];
                sample.resize(sample.size()/2);step*=2;
            }
        }
        ensure(dst->RasterIO(GF_Write,0,y,w,1,row.data(),w,1,GDT_Float64,0,0)==CE_None,"位移写入失败");
    }
    CPLErrorReset();out.reset();ensure(CPLGetLastErrorType()<CE_Failure&&n>0&&!stop.load(),"导入取消、输出失败或没有有效像元");
    double limit=std::max(.01,los::quantile(sample,.98));
    QJsonObject report{{"externalLos",true},{"inputUnit",unit},{"inputPositive",positive},{"inputScale",scale},{"inputOffset",offset},
        {"width",w},{"height",h},{"validPixels",double(n)},{"gridCoveragePercent",100.*n/(double(w)*h)},
        {"unit","mm"},{"positive","toward_satellite"},{"limitMm",limit},{"qualityBasis","finite_mask_only"}};
    auto band=stage::band(name,"","displacement",w,h,true);
    band.remove("subSwath");
    stage::publish(QDir(dir.path()),"displacement","LOSDisplacement",file,false,{band},report);
    auto path=dir.filePath("displacement.qsar");
    auto root=stage::read(path);
    for(auto k:{"externalLos","unit","positive","limitMm"})root[k]=report.value(k);
    root["mapGrid"]=true;stage::save(path,root);validate(path);
    dir.setAutoRemove(false);return path;
}
}
