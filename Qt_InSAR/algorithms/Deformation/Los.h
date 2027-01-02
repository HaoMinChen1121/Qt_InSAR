#include "products/ProductDirectory.h"
#pragma once
#include "domain/spatial/InheritedGrid.h"
#include <gdal_priv.h>
#include <QRect>
#include <QRegion>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include <functional>
#include <limits>
#include "algorithms/Deformation/Los76.h"

namespace los {
using stage::ensure;
using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
using V=std::vector<double>;
constexpr double pi=3.141592653589793;
struct Options {
    QString input,output,asfPhase,asfLos;
    QJsonObject obs;
    QRect roi;
    int grade=2;
    double limit=0;
    QString dem76,delay76,coherence76;
    int mode76=0;
    QVector<QRect> areas76;
};
inline QJsonObject observation(QString path){
    for(int i=0;i<9&&!path.isEmpty();++i){
        auto d=stage::read(path);
        if(d["observation"].isObject())return d["observation"].toObject();
        auto base=QFileInfo(path).dir();
        if(d["productType"]=="Interferogram"){
            auto m=d["metadata"].toObject();
            auto r=m["pair"].toObject();
            r["wavelengthM"]=m["processing"].toObject()["interferogram"].toObject()["wavelength"];
            r["origin"]="legacy IFG - confirm";
            return r;
        }
        path=provenance::resolve(base,d,"source");
        if(path.endsWith(".tif",Qt::CaseInsensitive))path=QFileInfo(path).dir().filePath("unwrapped.qsar");
    }
    return {};
}
inline double factor(const QJsonObject& o){
    auto time=[](QString t){
        auto d=QDateTime::fromString(t,Qt::ISODate);
        if(d.timeSpec()==Qt::LocalTime)d.setTimeSpec(Qt::UTC);
        return d;
    };
    auto m=time(o["masterTime"].toString()),s=time(o["slaveTime"].toString());
    double w=o["wavelengthM"].toDouble();
    ensure(m.isValid()&&s.isValid()&&m!=s&&w>0&&w<2,"Check acquisition times and wavelength (m)");
    double hz=o["frequencyHz"].toDouble();
    if(o.contains("frequencyHz"))ensure(hz>0&&std::abs(w*hz/299792458.-1)<1e-5,"Wavelength and frequency disagree");
    ensure(o["order"]=="master*conj(slave)"&&o["flatEarthRemoved"].toBool()&&o["topographicPhaseRemoved"].toBool(),"Require differential phase and known convention");
    return (m<s?-1.:1.)*1000*w/(4*pi);
}
inline double quantile(V& a,double f){
    ensure(!a.empty(),"No valid samples");
    auto k=size_t(f*(a.size()-1));std::nth_element(a.begin(),a.begin()+k,a.end());
    if(f==.5&&a.size()%2==0)return (a[k]+*std::min_element(a.begin()+k+1,a.end()))*.5;
    return a[k];
}
struct Raster {
    DS ds{nullptr,GDALClose};
    V line;double gt[6],nd=0;int w,h,has=0;
    Raster(QString path,Raster* like=nullptr){
        ds.reset(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)));
        ensure(ds&&ds->GetRasterCount()==1&&ds->GetSpatialRef()&&ds->GetGeoTransform(gt)==CE_None,path+" requires georeferencing");
        w=ds->GetRasterXSize();h=ds->GetRasterYSize();line.resize(w);
        nd=ds->GetRasterBand(1)->GetNoDataValue(&has);
        if(like){
            ensure(w==like->w&&h==like->h&&ds->GetSpatialRef()->IsSame(like->ds->GetSpatialRef()),"Grid mismatch: "+path);
            spatial::PixelGrid other;
            ensure(other.init(like->gt,w,h)&&other.aligned(gt),"Pixel origin/spacing mismatch: "+path);
            auto point=[](GDALDataset* p){return QString::fromUtf8(p->GetMetadataItem("AREA_OR_POINT"))=="Point";};
            ensure(point(ds.get())==point(like->ds.get()),"Pixel registration mismatch: "+path);
        }
    }
    void read(int y){
        auto b=ds->GetRasterBand(1);
        ensure(b->RasterIO(GF_Read,0,y,w,1,line.data(),w,1,GDT_Float64,0,0)==CE_None,"Read failed");
        if(has)for(auto& v:line)if(v==nd)v=NAN;
        if(!(b->GetMaskFlags()&(GMF_ALL_VALID|GMF_NODATA))){
            std::vector<unsigned char> ok(w);
            ensure(b->GetMaskBand()->RasterIO(GF_Read,0,y,w,1,ok.data(),w,1,GDT_Byte,0,0)==CE_None,"Mask read failed");
            for(int x=0;x<w;x++)if(!ok[x])line[x]=NAN;
        }
    }
    double operator[](int i)const{return line[i];}
};
inline QString band(QString path,QString suffix){
    for(auto v:stage::read(path)["bands"].toArray()){
        auto file=v.toObject()["file"].toString();
        if(file.endsWith("_"+suffix+"_geo.tif"))return QFileInfo(path).dir().absoluteFilePath(file);
    }
    return {};
}
// Online centered covariance for z = a + b E + c N. Diagnostic only.
struct Plane {
    double n=0,x=0,y=0,z=0,xx=0,xy=0,yy=0,xz=0,yz=0,zz=0;
    void add(double e,double north,double v){
        double dx=e-x,dy=north-y,dz=v-z;
        ++n;x+=dx/n;y+=dy/n;z+=dz/n;
        xx+=dx*(e-x);xy+=dx*(north-y);yy+=dy*(north-y);
        xz+=dx*(v-z);yz+=dy*(v-z);zz+=dz*(v-z);
    }
    QJsonObject report()const{
        double det=xx*yy-xy*xy;
        if(n<4||det<=1e-12*xx*yy)return {};
        double b=(yy*xz-xy*yz)/det,c=(xx*yz-xy*xz)/det;
        double residual=std::max(0.,zz-b*xz-c*yz);
        QJsonObject r{{"pixels",n},{"eastMmKm",b},{"northMmKm",c},{"residualRmsMm",std::sqrt(residual/n)},
          {"centerEastKm",x},{"centerNorthKm",y},{"centerMm",z}};
        if(zz>0)r["rSquared"]=1-residual/zz;
        return r;
    }
};
struct Stats {
    double n=0,sum=0,sq=0,absSum=0,peak=0;
    void add(double x){++n;sum+=x;sq+=x*x;absSum+=std::abs(x);peak=std::max(peak,std::abs(x));}
    QJsonObject json()const{
        if(!n)return {};
        return {{"pixels",n},{"meanMm",sum/n},{"maeMm",absSum/n},{"rmsMm",std::sqrt(sq/n)},{"maxAbsMm",peak}};
    }
};
} // namespace los
