#include "renderers/SarRasterSource.h"
#include "renderers/SarSpatialGrid.h"
#pragma once
#include <gdal_priv.h>
#include <QImage>
#include <QRect>
#include <QString>
#include <QVector>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <atomic>
#include <memory>
#include <cmath>
#include <algorithm>

namespace sarDisplay {
using Raster=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
inline Raster openDisplay(QString path){
    return Raster(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
}
// Keep source axes intact. For near-polar scenes select the nearest
// north-up/east-right orientation, without interpolating the science grid.
struct Orientation {
    int x=1,y=1;
    bool known=false;
    static Orientation from(GDALDataset* d){
        if(!d)return {};
        double t[6]={};
        if(d->GetGCPCount()>=3){
            auto s=d->GetGCPSpatialRef();
            if(!s||!s->IsGeographic()||!GDALGCPsToGeoTransform(d->GetGCPCount(),d->GetGCPs(),t,TRUE))return {};
            if(std::abs(t[1])*d->GetRasterXSize()>180)return {};
        }else if(!d->GetSpatialRef()||d->GetGeoTransform(t)!=CE_None)return {};
        if(!(std::abs(t[1])>std::abs(t[2])&&std::abs(t[5])>std::abs(t[4])))return {};
        return {t[1]<0?-1:1,t[5]>0?-1:1,true};
    }
};
struct Source {
    QString path,mask;
    double low=-25,high=0;
};
struct Recipe {
    Source a,b;
    bool db=true;
    int mode=0; // single, RGB, ratio, power difference, swipe
    double diffLow=0,diffHigh=0;
    double gamma=1,ratioLow=-5,ratioHigh=20;
    bool measurement=false,complexInput=false;
    QString linkedDn;
    Source linkedPower;
};
using Cancel=std::shared_ptr<std::atomic_bool>;
inline int progress(double,const char*,void* flag){return !static_cast<std::atomic_bool*>(flag)->load();}
struct GdalSource final:ISarRasterSource {
    GDALDataset& dataset;
    BandDescriptor band;
    Cancel stop;
    GdalSource(GDALDataset& d,QString id,Quantity q,Cancel token)
        :dataset(d),band{id,{},{},{d.GetRasterXSize(),d.GetRasterYSize()},q},stop(token){}
    BandDescriptor descriptor()const override{return band;}
    int read(QRect r,QSize size,float* dst)override{
        if(!valid(r,size,dst)||!dataset.GetRasterCount()||!stop||stop->load())return -1;
        GDALRasterIOExtraArg args;INIT_RASTERIO_EXTRA_ARG(args);
        args.pfnProgress=progress;args.pProgressData=stop.get();
        return dataset.GetRasterBand(1)->RasterIO(GF_Read,r.x(),r.y(),r.width(),r.height(),dst,
            size.width(),size.height(),GDT_Float32,0,0,&args)==CE_None&&!stop->load()?size.height():-1;
    }
};
struct Handles {
    Raster raster{nullptr,GDALClose},mask{nullptr,GDALClose};
};
inline bool window(const Source& src,QRect r,QSize size,QVector<float>& data,const Cancel& stop,Handles* reuse=nullptr){
    Handles local;
    auto& handles=reuse?*reuse:local;
    data.resize(size.width()*size.height());
    for(int k=0;k<2;++k){
        if(k&&src.mask.isEmpty())break;
        if(stop->load())return false;
        auto& d=k?handles.mask:handles.raster;
        if(!d)d=openDisplay(k?src.mask:src.path);
        if(!d||!d->GetRasterCount())return false;
        auto band=d->GetRasterBand(1);
        QVector<float> mask;
        if(k)mask.resize(data.size());
        auto ptr=k?mask.data():data.data();
        GdalSource reader(*d,k?src.mask:src.path,k?Quantity::Mask:Quantity::Power,stop);
        if(reader.read(r,size,ptr)!=size.height())return false;
        int has=0;double nodata=band->GetNoDataValue(&has);
        for(int i=0;i<data.size();++i)
            if(!(ptr[i]>0)||!std::isfinite(ptr[i])||(has&&ptr[i]==nodata))data[i]=NAN;
    }
    return true;
}
inline QImage colorize(const Recipe& s,QSize size,const QVector<float>& a,const QVector<float>& b,Cancel stop){
    QImage out(size,QImage::Format_ARGB32);
    if(out.isNull())return {};
    auto stretch=[&](double v,double l,double h){
        if(!(h>l))return 127;
        double f=std::clamp((v-l)/(h-l),0.,1.);
        return qRound(255*(s.gamma==1?f:std::pow(f,1./s.gamma)));
    };
    auto gray=[](int n){return qRgb(n,n,n);};
    for(int y=0;y<size.height();++y){
        if(stop->load())return {};
        auto row=reinterpret_cast<QRgb*>(out.scanLine(y));
        for(int x=0;x<size.width();++x){
            int i=y*size.width()+x;
            row[x]=0;
            if(!std::isfinite(a[i])||(s.mode&&!std::isfinite(b[i])))continue;
            double u=10.*std::log10(double(a[i]));
            int red=stretch(s.db||s.mode?u:a[i],s.a.low,s.a.high);
            if(!s.mode){row[x]=gray(red);continue;}
            double v=10.*std::log10(double(b[i]));
            int green=stretch(v,s.b.low,s.b.high);
            int blue=stretch(u-v,s.ratioLow,s.ratioHigh);
            if(s.mode==1)row[x]=qRgb(red,green,blue);
            if(s.mode==2)row[x]=gray(blue);
            if(s.mode==3){
                bool custom=s.diffHigh>s.diffLow;
                row[x]=gray(stretch(double(a[i])-b[i],custom?s.diffLow:-std::pow(10.,s.b.high/10),
                                    custom?s.diffHigh:std::pow(10.,s.a.high/10)));
            }
            if(s.mode==4)row[x]=qRgb(red,green,0);
        }
    }
    return out;
}
// Raw measurements use nearest samples. Preserve I/Q until magnitude calculation.
inline bool magnitudeWindow(const Recipe& s,QRect r,QSize size,QVector<float>& a,Cancel stop){
    if(!s.complexInput)return window(s.a,r,size,a,stop);
    auto ds=openDisplay(s.a.path);
    if(!ds||!ds->GetRasterCount()||stop->load())return false;
    auto band=ds->GetRasterBand(1);
    if(!GDALDataTypeIsComplex(band->GetRasterDataType()))return false;
    a.resize(size.width()*size.height());
    QVector<float> iq(2*a.size());
    GDALRasterIOExtraArg args;INIT_RASTERIO_EXTRA_ARG(args);
    args.pfnProgress=progress;args.pProgressData=stop.get();
    if(band->RasterIO(GF_Read,r.x(),r.y(),r.width(),r.height(),iq.data(),size.width(),size.height(),
                       GDT_CFloat32,0,0,&args)!=CE_None||stop->load())return false;
    for(int i=0;i<a.size();++i){
        float v=std::hypot(iq[2*i],iq[2*i+1]);
        a[i]=v>0?v:NAN;
    }
    return true;
}
inline QImage rawTile(const Recipe& s,QRect r,int stride,Cancel stop){
    QSize size((r.width()+stride-1)/stride,(r.height()+stride-1)/stride);
    QVector<float> a;
    if(!magnitudeWindow(s,r,size,a,stop))return {};
    for(auto& v:a)v*=v;
    return colorize(s,size,a,{},stop);
}
inline QImage paint(Recipe s,QRect r,QSize size,Cancel stop){
    QVector<float> a,b;
    if(!window(s.a,r,size,a,stop)||(s.mode&&!window(s.b,r,size,b,stop)))return {};
    return colorize(s,size,a,b,stop);
}
}
