#pragma once
#include "io/QSAR/TerrainBandReader.h"
#include <QRect>
#include <QVector>
#include <gdal_priv.h>
#include <cmath>
#include <stdexcept>
#include <memory>
#include <limits>

namespace sar74 {
struct Source { QString path,name; int dx=0,dy=0; QString mask; };
namespace mapio {
using Dataset=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
inline void require(bool test,const QString& message){
    if(!test)throw std::runtime_error(message.toStdString());
}
inline Dataset open(const QString& path){
    GDALAllRegister();
    Dataset ds(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
    require(ds&&ds->GetRasterCount()==1&&ds->GetSpatialRef()&&ds->GetSpatialRef()->IsProjected(),
            "需要投影坐标系单波段影像 "+path);
    return ds;
}
inline void grid(GDALDataset* ds,double* gt){
    require(ds->GetGeoTransform(gt)==CE_None&&gt[1]>0&&gt[5]<0&&gt[2]==0&&gt[4]==0,
            "仅支持北向无旋转格网");
    for(int i=0;i<6;++i)require(std::isfinite(gt[i]),"无效格网参数");
}
inline int offset(double d){
    require(std::abs(d)<2147483647.&&std::abs(d-std::round(d))<=1e-6,"格网原点未对齐整数像元");
    return int(std::round(d));
}
inline Dataset maskFor(const QString& path,GDALDataset* ds){
    if(path.isEmpty())return Dataset(nullptr,GDALClose);
    auto m=open(path);
    require(m->GetRasterXSize()==ds->GetRasterXSize()&&m->GetRasterYSize()==ds->GetRasterYSize()
            &&m->GetSpatialRef()->IsSame(ds->GetSpatialRef())&&m->GetRasterBand(1)->GetRasterDataType()==GDT_Byte,
            "有效掩膜尺寸、数据类型或坐标系不匹配");
    double a[6],b[6];grid(m.get(),a);grid(ds,b);
    for(int i=0;i<6;++i)require(std::abs(a[i]-b[i])<=1e-10,"有效掩膜格网不一致");
    return m;
}
}
inline QSize validate(QVector<Source>& sources,double& pixelX,double& pixelY){
    using namespace mapio;
    require(!sources.isEmpty(),"未选择影像");
    auto first=open(sources.first().path);
    double gt[6];grid(first.get(),gt);
    auto ref=first->GetSpatialRef();
    double unit=ref->GetLinearUnits();
    require(unit>0&&std::isfinite(unit),"无效投影单位");
    pixelX=unit*gt[1];pixelY=-unit*gt[5];
    for(auto& src:sources){
        auto ds=open(src.path);
        auto band=ds->GetRasterBand(1);
        int s=0,o=0;double scale=band->GetScale(&s),shift=band->GetOffset(&o);
        auto meta=terrainBand::read(src.path);
        require(!meta.value("rtcAux").toBool()&&meta.value("unit").toString("linear power")=="linear power"
            &&!GDALDataTypeIsComplex(band->GetRasterDataType())&&(!s||scale==1)&&(!o||shift==0)
            &&!EQUAL(band->GetUnitType(),"dB")&&!QString::fromUtf8(band->GetDescription()).contains("dB",Qt::CaseInsensitive),
            "仅支持线性功率波段 "+src.path);
        double t[6];grid(ds.get(),t);
        require(ref->IsSame(ds->GetSpatialRef())&&std::abs(t[1]/gt[1]-1)<1e-12&&std::abs(t[5]/gt[5]-1)<1e-12,
                "投影或像元间距不一致");
        src.dx=offset((t[0]-gt[0])/gt[1]);src.dy=offset((t[3]-gt[3])/gt[5]);
        auto file=meta.value("mask").toString();
        if(!file.isEmpty())src.mask=QFileInfo(src.path).dir().absoluteFilePath(file);
        maskFor(src.mask,ds.get());
    }
    return QSize(first->GetRasterXSize(),first->GetRasterYSize());
}
inline QVector<double> read(Source src,QRect window,QSize output){
    using namespace mapio;
    int w=output.width(),h=output.height();
    require(window.isValid()&&output.isValid()&&w>0&&h>0&&qint64(w)*h<2147483647/8,"无效读取窗口或读取量过大");
    QVector<double> values(w*h,std::numeric_limits<double>::quiet_NaN());
    auto ds=open(src.path);
    auto m=maskFor(src.mask,ds.get());
    auto b=ds->GetRasterBand(1);
    int has=0;double nodata=b->GetNoDataValue(&has);
    // Pixel-centre nearest neighbour. Keep common sample locations even with partial overlap.
    auto sample=[](int pos,int length,int count){return (2LL*pos+1)*length/(2LL*count);};
    qint64 x0=qint64(window.x())-src.dx,y0=qint64(window.y())-src.dy;
    qint64 left=qMax<qint64>(0,x0),right=qMin<qint64>(ds->GetRasterXSize(),x0+window.width());
    if(right<=left)return values;
    int n=int(right-left);
    QVector<double> row(n);
    QVector<GByte> mask(n),external(n,1);
    int prev=-1;
    for(int j=0;j<h;++j){
        auto y=y0+sample(j,window.height(),h);
        if(y<0||y>=ds->GetRasterYSize())continue;
        if(y!=prev){
            auto fetch=[&](GDALRasterBand* rb,void* data,GDALDataType type){
                require(rb&&rb->RasterIO(GF_Read,int(left),int(y),n,1,data,n,1,type,0,0)==CE_None,"栅格读取失败 "+src.path);
            };
            fetch(b,row.data(),GDT_Float64);fetch(b->GetMaskBand(),mask.data(),GDT_Byte);
            if(m)fetch(m->GetRasterBand(1),external.data(),GDT_Byte);
            prev=int(y);
        }
        for(int i=0;i<w;++i){
            auto k=x0+sample(i,window.width(),w)-left;
            if(k<0||k>=n)continue;
            double z=row[int(k)];
            if(mask[int(k)]&&external[int(k)]&&std::isfinite(z)&&z>0&&(!has||z!=nodata))values[j*w+i]=z;
        }
    }
    return values;
}
}
