#pragma once
#include "BackscatterProduct.h"
#include <algorithm>
#include <cmath>

namespace speckle {
enum Method { Boxcar, Lee, Enhanced, Frost, Refined };
inline QStringList names(){return {"Boxcar","Lee","Enhanced Lee","Frost","Refined Lee"};}
struct Options { Method method=Lee; int size=5; double looks=4.4,damping=1; };
struct Moments {
    int n=0;
    double sum=0,sq=0;
    void add(double v){if(v>0){++n;sum+=v;sq+=v*v;}}
    double mean()const{return n?sum/n:0;}
    double variance()const{return n>1?std::max(0.,(sq-sum*mean())/(n-1)):0.;}
    double cv2()const{return sum?variance()/(mean()*mean()):0;}
    double lee(double z,double noise)const{
        double v=variance(),m=mean();
        double weight=v?std::max(0.,(v-noise*m*m)/((1+noise)*v)):0;
        return m+weight*(z-m);
    }
};
// Zero padding marks excluded neighbours. The centre always belongs to the chosen half-window.
inline double refined(const float* p,int stride,const Moments& all,double fallback){
    Moments sub[9];double noise[9];int count=0;
    for(int i=0;i<9;++i){
        auto c=p+2*((i/3-1)*stride+i%3-1);
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)sub[i].add(c[y*stride+x]);
        if(sub[i].n==9)noise[count++]=sub[i].cv2();
    }
    if(count<5)return all.lee(*p,fallback);
    std::sort(noise,noise+count);
    double nv=0;for(int i=0;i<5;++i)nv+=noise[i]*.2;
    constexpr int dx[]={1,0,1,1},dy[]={0,1,1,-1};
    int nx=0,ny=0;double best=-1;
    for(int i=0;i<4;++i){
        int d=dx[i]+3*dy[i];
        auto a=sub[4+d],b=sub[4-d];
        if(a.n<5||b.n<5)continue;
        double gradient=std::abs(a.mean()-b.mean());
        if(gradient<=best)continue;
        best=gradient;
        int side=std::abs(a.mean()-sub[4].mean())<=std::abs(b.mean()-sub[4].mean())?1:-1;
        nx=side*dx[i];ny=side*dy[i];
    }
    if(best<=0)return all.lee(*p,nv);
    Moments half;
    for(int y=-3;y<=3;++y)for(int x=-3;x<=3;++x)
        if(nx*x+ny*y>=0)half.add(p[y*stride+x]);
    return half.lee(*p,nv);
}
inline float pixel(const float* p,int stride,const Options& o){
    if(!(*p>0))return -9999;
    const int r=o.size/2;
    Moments m;
    for(int y=-r;y<=r;++y)for(int x=-r;x<=r;++x)m.add(p[y*stride+x]);
    if(o.method==Boxcar)return m.mean();
    if(o.method==Lee)return m.lee(*p,1/o.looks);
    if(o.method==Refined)return refined(p,stride,m,1/o.looks);
    if(o.method==Enhanced){
        double c=std::sqrt(m.cv2()),u=1/std::sqrt(o.looks),maxC=std::sqrt(1+2/o.looks);
        if(c<=u)return m.mean();
        if(c>=maxC)return *p;
        return *p+(m.mean()-*p)*std::exp(-o.damping*(c-u)/(maxC-c));
    }
    double k=o.damping*m.cv2(),sum=0,total=0;
    for(int y=-r;y<=r;++y)for(int x=-r;x<=r;++x){
        double v=p[y*stride+x];if(v<=0)continue;
        double weight=std::exp(-k*std::sqrt(double(x*x+y*y)));
        sum+=weight*v;total+=weight;
    }
    return sum/total;
}

inline QString run(QString manifest,QString bandPath,QString folder,Options o,grd::Progress& progress,int rows=64){
    using namespace grd;
    require(o.method>=Boxcar&&o.method<=Refined&&o.size>=3&&o.size<=15&&o.size%2&&
        (o.method!=Refined||o.size==7)&&o.looks>=1&&o.looks<=100&&o.damping>0&&o.damping<=100&&rows>0&&rows<=128,"无效滤波参数");
    auto product=backscatter::Product::read(manifest);
    auto root=product.metadata;
    require(!root.contains("speckle")&&!root["terrainCorrected"].toBool(),"请选择未滤波的原始格网定标产品");
    backscatter::Band b;
    for(auto item:product.bands)if(!item.mask&&item.path==bandPath)b=item;
    require(!b.path.isEmpty(),"请选择线性功率波段");
    auto data=b.data;
    int w=data["width"].toInt(),h=data["height"].toInt(),r=o.size/2;
    require(w>0&&w<=1000000&&h>0&&h<100000000,"格网尺寸异常");
    Dataset src((GDALDataset*)GDALOpen(b.path.toUtf8(),GA_ReadOnly),GDALClose);
    require(bool(src),"读取输入失败");
    auto in=src->GetRasterBand(1);
    int has=0;double nodata=in->GetNoDataValue(&has);
    Dataset mask(nullptr,GDALClose);
    GDALRasterBand* validity=in->GetMaskBand();
    if(!data["mask"].toString().isEmpty()){
        QString path=QFileInfo(b.path).dir().filePath(data["mask"].toString());
        mask.reset((GDALDataset*)GDALOpen(path.toUtf8(),GA_ReadOnly));
        require(mask&&mask->GetRasterXSize()==w&&mask->GetRasterYSize()==h,"掩膜读取失败");
        validity=mask->GetRasterBand(1);
    }
    require(validity&&QDir(folder).exists(),"缺少掩膜或输出目录");
    QTemporaryDir tmp(QDir(folder).absoluteFilePath(".speckle-XXXXXX"));
    require(tmp.isValid(),"无法创建临时目录");
    QString file=QFileInfo(b.path).fileName(),maskName="filtered_valid.tif";
    require(file.compare(maskName,Qt::CaseInsensitive)!=0,"文件名冲突");
    auto out=create(tmp.filePath(file),src.get(),false),valid=create(tmp.filePath(maskName),src.get(),true);
    Stats lin,db;
    int stride=w+2*r;
    std::vector<float> buf(size_t(stride)*(rows+2*r)),line(w);
    std::vector<unsigned char> flags(w);
    for(int y=0;y<h;y+=rows){
        int n=std::min(rows,h-y);
        std::fill(buf.begin(),buf.end(),0.f);
        for(int j=std::max(0,y-r);j<std::min(h,y+n+r);++j){
            require(!progress.cancel,"已取消");
            auto row=buf.data()+(j-y+r)*stride+r;
            io(in,j,row,GDT_Float32,false);io(validity,j,flags.data(),GDT_Byte,false);
            for(int x=0;x<w;++x)if(!flags[x]||!std::isfinite(row[x])||row[x]<=0||(has&&row[x]==nodata))row[x]=0;
        }
        for(int j=0;j<n;++j){
            require(!progress.cancel,"已取消");
            auto row=buf.data()+(j+r)*stride+r;
            for(int x=0;x<w;++x){
                float v=line[x]=pixel(row+x,stride,o);
                flags[x]=v>0;
                if(v>0){double d=10*std::log10(double(v));lin.push(v,d);db.push(d,d);}
            }
            io(out->GetRasterBand(1),y+j,line.data(),GDT_Float32);
            io(valid->GetRasterBand(1),y+j,flags.data(),GDT_Byte);
            progress.percent=int(99LL*(y+j+1)/h);
        }
    }
    CPLErrorReset();out.reset();valid.reset();
    require(CPLGetLastErrorType()<CE_Failure&&lin.count,"写入失败或没有有效像元");
    data["stats"]=lin.json();data["dbStats"]=db.json();data["mask"]=maskName;data["defaultVisible"]=true;
    root["bands"]=QJsonArray{data};
    QJsonArray reports;
    for(auto v:root["reports"].toArray())if(v.toObject()["polarization"]==b.pol)reports.append(v);
    root["reports"]=reports;
    root["calibrationVersion"]=root["softwareVersion"];root["softwareVersion"]=INSAR_VERSION;
    root["created"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    root["speckle"]=QJsonObject{{"method",names()[o.method]},{"window",o.size},{"looks",o.looks},
        {"damping",o.damping},{"parent",product.manifest},{"parentRelative",QDir(tmp.path()).relativeFilePath(product.manifest)},{"domain","linear power"},{"coverage",double(lin.count)/w/h}};
    save(tmp.filePath("speckle_quality.json"),root);
    save(tmp.filePath("filtered.qsar"),root);
    QString dest=QDir(folder).absoluteFilePath("GRD_FILTER_"+QUuid::createUuid().toString(QUuid::WithoutBraces).left(12));
    require(!progress.cancel,"已取消");
    require(QDir().rename(tmp.path(),dest),"无法提交滤波成果");
    tmp.setAutoRemove(false);progress.percent=100;return dest+"/filtered.qsar";
}
}
