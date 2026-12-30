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
inline bool aligned(GDALDataset* a,GDALDataset* b){
    if(!a||!b||a->GetRasterXSize()!=b->GetRasterXSize()||a->GetRasterYSize()!=b->GetRasterYSize()
        ||a->GetGCPCount()!=b->GetGCPCount())return false;
    auto same=[](const OGRSpatialReference* s,const OGRSpatialReference* t){return s&&t?s->IsSame(t)!=0:s==t;};
    if(!same(a->GetGCPSpatialRef(),b->GetGCPSpatialRef())||!same(a->GetSpatialRef(),b->GetSpatialRef()))return false;
    for(int i=0;i<a->GetGCPCount();++i){
        auto u=a->GetGCPs()[i],v=b->GetGCPs()[i];
        if(u.dfGCPLine!=v.dfGCPLine||u.dfGCPPixel!=v.dfGCPPixel||
           std::abs(u.dfGCPX-v.dfGCPX)>1e-6||std::abs(u.dfGCPY-v.dfGCPY)>1e-6)return false;
    }
    double x[6],y[6];auto code=a->GetGeoTransform(x);
    return code==b->GetGeoTransform(y)&&(code!=CE_None||std::equal(x,x+6,y));
}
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
};
using Cancel=std::shared_ptr<std::atomic_bool>;
inline int progress(double,const char*,void* flag){return !static_cast<std::atomic_bool*>(flag)->load();}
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
        GDALRasterIOExtraArg args;INIT_RASTERIO_EXTRA_ARG(args);
        args.pfnProgress=progress;args.pProgressData=stop.get();
        QVector<float> mask;
        if(k)mask.resize(data.size());
        auto ptr=k?mask.data():data.data();
        if(band->RasterIO(GF_Read,r.x(),r.y(),r.width(),r.height(),ptr,size.width(),size.height(),
                          GDT_Float32,0,0,&args)!=CE_None)return false;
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
inline QImage paint(Recipe s,QRect r,QSize size,Cancel stop){
    QVector<float> a,b;
    if(!window(s.a,r,size,a,stop)||(s.mode&&!window(s.b,r,size,b,stop)))return {};
    return colorize(s,size,a,b,stop);
}
}
