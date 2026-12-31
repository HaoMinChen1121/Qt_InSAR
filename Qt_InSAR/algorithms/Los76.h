#pragma once
#include <gdal_utils.h>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QJsonArray>
#include <memory>
#include <cmath>
namespace los76 {
// Only external data may be warped. Use the exact target affine (including rotation).
inline QString align(const QString& path,GDALDataset* target,const QString& dest,QJsonObject& record){
    using stage::ensure;
    using Ptr=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
    Ptr src(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
    double a[6],b[6],inv[6];
    ensure(src&&src->GetRasterCount()==1&&src->GetSpatialRef()&&src->GetGeoTransform(a)==CE_None&&GDALInvGeoTransform(a,inv)
        &&target->GetGeoTransform(b)==CE_None,"外部单波段栅格缺少有效空间定位 "+path);
    int w=target->GetRasterXSize(),h=target->GetRasterYSize();
    QJsonArray gt;for(double v:a)gt.append(v);
    record={{"source",path},{"sourceWkt",QString::fromUtf8(src->GetProjectionRef())},{"sourceTransform",gt},
        {"width",src->GetRasterXSize()},{"height",src->GetRasterYSize()},{"method","native"}};
    auto point=[](GDALDataset* d){return QString::fromUtf8(d->GetMetadataItem("AREA_OR_POINT"))=="Point";};
    const char* registration=point(target)?"Point":"Area";
    record["sourceRegistration"]=QString::fromLatin1(point(src.get())?"Point":"Area");
    record["targetRegistration"]=QString::fromLatin1(registration);
    spatial::PixelGrid grid;
    if(src->GetRasterXSize()==w&&src->GetRasterYSize()==h&&src->GetSpatialRef()->IsSame(target->GetSpatialRef())
       &&grid.init(b,w,h)&&grid.aligned(a)&&point(src.get())==point(target))return path;
    Ptr dst(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(dest.toUtf8(),w,h,1,GDT_Float64,nullptr),GDALClose);
    ensure(dst&&dst->SetSpatialRef(target->GetSpatialRef())==CE_None&&dst->SetGeoTransform(b)==CE_None
        &&dst->GetRasterBand(1)->SetNoDataValue(NAN)==CE_None,"无法创建对齐格网");
    ensure(dst->SetMetadataItem("AREA_OR_POINT",registration)==CE_None,"无法写入像元约定");
    char** args=nullptr;
    // Prevent GDALWarp from copying source AREA_OR_POINT onto our target grid.
    // GDAL already exposes corner-based affines for both conventions.
    for(auto s:{"-nomd","-r","near","-et","0","-wo","INIT_DEST=NO_DATA","-dstnodata","nan","-ovr","NONE"})args=CSLAddString(args,s);
    auto opt=GDALWarpAppOptionsNew(args,nullptr);CSLDestroy(args);
    ensure(opt!=nullptr,"GDAL 重投影参数错误");
    GDALDatasetH in=src.get();int usage=0;
    auto result=GDALWarp(nullptr,dst.get(),1,&in,opt,&usage);
    GDALWarpAppOptionsFree(opt);
    ensure(result&&!usage,"外部栅格重投影失败 "+path);
    ensure(dst->SetMetadataItem("AREA_OR_POINT",registration)==CE_None,"写入目标像元约定失败 "+path);
    dst.reset();
    Ptr saved(static_cast<GDALDataset*>(GDALOpen(dest.toUtf8(),GA_ReadOnly)),GDALClose);
    double actual[6];
    ensure(saved&&saved->GetGeoTransform(actual)==CE_None&&grid.init(b,w,h)&&grid.aligned(actual),
           "重投影后像元原点或间距不一致 "+path);
    ensure(point(saved.get())==point(target),"重投影后像元约定不一致，目标为 "+QString::fromLatin1(registration)+"，源文件 "+path);
    record["method"]="nearest_to_local";
    return dest;
}
// Remove planar covariance before estimating the height term.
struct Height {
    double n=0,m[4]={},s[4][4]={};
    void add(double x,double y,double z,double mm){
        double v[]={x,y,z,mm},d[4];++n;
        for(int i=0;i<4;i++){d[i]=v[i]-m[i];m[i]+=d[i]/n;}
        for(int i=0;i<4;i++)for(int j=i;j<4;j++)s[i][j]+=d[i]*(v[j]-m[j]);
    }
    QJsonObject report()const{
        QJsonObject r{{"pixels",n},{"status","insufficient"}};
        double det=s[0][0]*s[1][1]-s[0][1]*s[0][1];
        if(n<30||det<=1e-10*s[0][0]*s[1][1])return r;
        auto partial=[&](int i,int j){
            double x=(s[1][1]*s[0][i]-s[0][1]*s[1][i])/det;
            double y=(s[0][0]*s[1][i]-s[0][1]*s[0][i])/det;
            return s[i][j]-x*s[0][j]-y*s[1][j];
        };
        double h=partial(2,2),z=partial(3,3),c=partial(2,3);
        if(h<=std::max(n,1e-9*s[2][2])||z<=1e-10*s[3][3])return r;
        r["status"]="diagnostic";r["partialCorrelation"]=c/std::sqrt(h*z);
        r["mmPerKmHeight"]=1000*c/h;r["residualRmsMm"]=std::sqrt(std::max(0.,z-c*c/h)/n);
        return r;
    }
};
inline int cycles(double v,double period){
    double k=std::round(v/period);
    return std::isfinite(k)&&std::abs(k)>=1&&std::abs(k)<=10000&&std::abs(v-k*period)<=.08*period?int(k):0;
}
}
