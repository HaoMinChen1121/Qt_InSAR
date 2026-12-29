#pragma once
#include "domain/Stage.h"
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <memory>
#include <map>
#include <cmath>
#include <algorithm>
namespace losprobe {
using stage::ensure;
inline QString num(double x){return std::isfinite(x)?QString::number(x,'g',12):QString();}
inline QByteArray csv(QStringList cells){
    for(auto& cell:cells){
        if(!cell.isEmpty()&&QString("=+-@").contains(cell.trimmed().left(1))){
            bool numeric=false;cell.toDouble(&numeric);if(!numeric)cell.prepend("'");
        }
        cell.replace("\"","\"\"");cell="\""+cell+"\"";
    }
    return (cells.join(",")+"\r\n").toUtf8();
}
struct Close{void operator()(GDALDataset* p)const{GDALClose(p);}};
struct Product {
    bool imported=false;
    QString path,identity,wkt;
    int w=0,h=0;
    double gt[6]={},inv[6]={},offset=NAN;
    std::map<QString,std::unique_ptr<GDALDataset,Close>> layers;
    explicit Product(QDir dir,bool independent=false){
        path=dir.absolutePath();
        auto root=stage::read(dir.filePath("displacement.qsar"));
        auto q=stage::read(dir.filePath("displacement_quality.json"));
        ensure(q["productType"]=="LOSDisplacement"&&q["unit"]=="mm"&&q["positive"]=="toward_satellite","请选中有效的 LOS 位移产品");
        identity=q["created"].toString()+"|"+q["source"].toString()+"|"+q["polarization"].toString();
        auto diff=q["localMinusASF"].toObject();
        if(diff["localCommonReferenceRad"].isDouble()&&q["referenceRad"].isDouble()&&q["mmPerRad"].isDouble())
            offset=q["mmPerRad"].toDouble()*(q["referenceRad"].toDouble()-diff["localCommonReferenceRad"].toDouble());
        for(auto item:root["bands"].toArray()){
            auto band=item.toObject();QString file=band["file"].toString(),kind=band["layerType"].toString();
            if(independent&&kind=="difference")continue;
            ensure(file==QFileInfo(file).fileName()&&file.endsWith(".tif")&&!layers.count(kind),"波段清单异常");
            auto& d=layers[kind];
            d.reset(static_cast<GDALDataset*>(GDALOpen(dir.filePath(file).toUtf8(),GA_ReadOnly)));
            double t[6];
            ensure(d&&d->GetRasterCount()==1&&d->GetSpatialRef()&&d->GetGeoTransform(t)==CE_None,"波段不可读 "+file);
            if(!w){
                w=d->GetRasterXSize();h=d->GetRasterYSize();wkt=QString::fromUtf8(d->GetProjectionRef());
                std::copy(t,t+6,gt);ensure(GDALInvGeoTransform(gt,inv),"无效坐标变换");
            }
            ensure(w==d->GetRasterXSize()&&h==d->GetRasterYSize()&&wkt==QString::fromUtf8(d->GetProjectionRef())&&std::equal(t,t+6,gt),"波段网格不同 "+file);
        }
        imported=root["externalLos"].toBool()&&q["externalLos"].toBool()&&q["qualityBasis"]=="finite_mask_only";
        if(imported)ensure(layers.size()==1&&layers.count("displacement"),"独立位移产品波段不一致");
        else for(auto k:{"displacement","mask","grade","reason","reference"})ensure(layers.count(k),"缺少 LOS 波段");
        ensure(w==q["width"].toInt()&&h==q["height"].toInt(),"报告尺寸不符");
    }
    QStringList sample(double east,double north,int size){
        double x,y;GDALApplyGeoTransform(inv,east,north,&x,&y);
        ensure(x>=0&&y>=0&&x<w&&y<h,"点位超出产品范围");
        ensure(size==1||size==3||size==5||size==9,"窗口无效");
        int col=int(x),row=int(y),r=size/2,left=qMax(0,col-r),top=qMax(0,row-r);
        int nx=qMin(w,col+r+1)-left,ny=qMin(h,row+r+1)-top,k=(row-top)*nx+col-left;
        auto read=[&](QString name){
            QVector<double> values(nx*ny,NAN);
            if(!layers.count(name))return values;
            auto band=layers.at(name)->GetRasterBand(1);
            ensure(band->RasterIO(GF_Read,left,top,nx,ny,values.data(),nx,ny,GDT_Float64,0,0)==CE_None,"读取失败 "+name);
            int has=0;double nd=band->GetNoDataValue(&has);
            if(has&&(name=="displacement"||name=="difference"))for(auto& v:values)if(v==nd)v=NAN;
            return values;
        };
        auto a=read("displacement"),m=read("mask"),grade=read("grade"),reason=read("reason"),ref=read("reference"),delta=read("difference");
        auto valid=[&](int i){return std::isfinite(a[i])&&(imported||(m[i]==1&&reason[i]==5&&grade[i]>0));};
        QVector<double> vals;double mean=0,m2=0,median=NAN;
        for(int i=0;i<a.size();++i)if(valid(i)){
            vals<<a[i];double d=a[i]-mean;mean+=d/vals.size();m2+=d*(a[i]-mean);
        }
        int n=vals.size();
        if(n){std::sort(vals.begin(),vals.end());median=(vals[(n-1)/2]+vals[n/2])/2;}
        double local=valid(k)?a[k]:NAN,d=valid(k)?delta[k]:NAN,common=local+offset;
        return {num(row+1),num(col+1),num(local),num(common),num(common-d),num(d),num(m[k]),num(grade[k]),num(reason[k]),num(ref[k]),num(size),num(n),num(nx*ny),num(n?mean:NAN),num(median),num(n?std::sqrt(m2/n):NAN)};
    }
};
}
