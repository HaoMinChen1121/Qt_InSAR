#pragma once
#include <QtMath>
#include "algorithms/Deformation/LosProbe.h"
#include <QLineF>
#include <QSet>
#include <functional>
namespace losprobe {
struct Station{
    QPointF xy;
    double distance=0,local=NAN,common=NAN,asf=NAN,delta=NAN,sd=NAN,elevation=NAN;
    int row=0,col=0,total=0,count=0,paired=0;
};
struct Profile{
    QVector<QPointF> line;
    QString identity,dir,name,dem,projection;
    int method=0;
    double step=80,width=0,slope=NAN,mean=NAN;
    int valid=0;
    QVector<Station> samples;
    QString methodName()const{return QStringList{"单像元","均值","中位数"}.value(method);}
    static double value(GDALDataset* ds,int x,int y){
        if(!ds)return NAN;
        double v;int has=0;
        auto band=ds->GetRasterBand(1);
        ensure(band->RasterIO(GF_Read,x,y,1,1,&v,1,1,GDT_Float64,0,0)==CE_None,"读取剖面像元失败");
        double nd=band->GetNoDataValue(&has);
        return (has&&v==nd)||!std::isfinite(v)?NAN:v;
    }
    double aggregate(QVector<double>& a)const{
        if(a.isEmpty())return NAN;
        if(method==2){std::sort(a.begin(),a.end());return (a[a.size()/2]+a[(a.size()-1)/2])/2;}
        double s=0;for(double v:a)s+=v;return s/a.size();
    }
    void run(Product& p,std::function<bool(int)> progress={}){
        auto ds=p.layers.at("displacement").get();
        auto sr=ds->GetSpatialRef();
        ensure(sr->IsProjected()&&std::abs(sr->GetLinearUnits()-1)<1e-8,"请选择以米为单位的投影 LOS 产品");
        ensure(line.size()>=2&&step>=1&&step<=1e6&&width>=0&&width<=1e5&&method>=0&&method<=2,"剖面参数无效");
        identity=p.identity;dir=p.path;samples.clear();valid=0;slope=mean=NAN;
        std::unique_ptr<GDALDataset,Close> terrain;
        double dt[6],dinv[6];
        if(!dem.isEmpty()){
            terrain.reset(static_cast<GDALDataset*>(GDALOpen(dem.toUtf8(),GA_ReadOnly)));
            ensure(terrain&&terrain->GetRasterCount()&&terrain->GetSpatialRef()&&sr->IsSame(terrain->GetSpatialRef())&&
                terrain->GetGeoTransform(dt)==CE_None&&GDALInvGeoTransform(dt,dinv),"DEM 需与 LOS 同坐标系且具有有效地理变换");
        }
        QVector<double> chain{0};
        for(int i=1;i<line.size();++i){
            double len=QLineF(line[i-1],line[i]).length();
            ensure(std::isfinite(len)&&len>.001,"相邻顶点重复或无效");chain<<chain.last()+len;
        }
        double length=chain.last();
        double cell=qMin(std::hypot(p.gt[1],p.gt[4]),std::hypot(p.gt[2],p.gt[5]));
        ensure(cell>0&&length/step<=50000&&width/cell<10000,"请增大间距或减小带宽");
        int half=method?qCeil(width/cell):0,segments=qCeil(length/step);
        ensure(qint64(segments+1)*(2*half+1)<=2000000,"横向采样过多，请增大间距或减小带宽");
        auto diff=p.layers.count("difference")?p.layers.at("difference").get():nullptr;
        int seg=1;double mx=0,my=0,sxx=0,sxy=0;
        for(int i=0;i<=segments;i++){
            if(progress&&i%32==0)ensure(progress(i*100/segments),"已取消");
            Station s;s.distance=qMin(length,i*step);
            while(seg<chain.size()-1&&s.distance>chain[seg])++seg;
            QPointF tangent=(line[seg]-line[seg-1])/(chain[seg]-chain[seg-1]);
            s.xy=line[seg-1]+tangent*(s.distance-chain[seg-1]);
            QPointF normal(-tangent.y(),tangent.x());
            QSet<qint64> seen;QVector<double> local,paired,external;
            for(int j=-half;j<=half;j++){
                auto q=s.xy+normal*(half?width*j/(2.*half):0.);
                double x,y;GDALApplyGeoTransform(p.inv,q.x(),q.y(),&x,&y);
                if(!(x>=0&&y>=0&&x<p.w&&y<p.h))continue;
                int c=int(x),r=int(y);
                if(!j){s.row=r+1;s.col=c+1;}
                qint64 key=qint64(r)*p.w+c;
                if(seen.contains(key))continue;
                seen.insert(key);++s.total;
                if(!p.imported&&(value(p.layers.at("mask").get(),c,r)!=1||value(p.layers.at("reason").get(),c,r)!=5||
                   !(value(p.layers.at("grade").get(),c,r)>0)))continue;
                double a=value(ds,c,r);if(!std::isfinite(a))continue;
                local<<a;
                double d=value(diff,c,r);
                if(std::isfinite(d)&&std::isfinite(p.offset)){paired<<a+p.offset;external<<a+p.offset-d;}
            }
            s.local=aggregate(local);s.common=aggregate(paired);s.asf=aggregate(external);s.delta=s.common-s.asf;
            s.count=local.size();s.paired=paired.size();
            if(s.count){
                double avg=0,var=0;for(double a:local)avg+=a/s.count;
                for(double a:local)var+=(a-avg)*(a-avg);
                s.sd=std::sqrt(var/s.count);
                ++valid;double dx=s.distance-mx;mx+=dx/valid;my+=(s.local-my)/valid;
                sxx+=dx*(s.distance-mx);sxy+=dx*(s.local-my);
            }
            if(terrain){
                double x,y;GDALApplyGeoTransform(dinv,s.xy.x(),s.xy.y(),&x,&y);
                if(x>=0&&y>=0&&x<terrain->GetRasterXSize()&&y<terrain->GetRasterYSize()){
                    auto b=terrain->GetRasterBand(1);
                    s.elevation=value(terrain.get(),int(x),int(y))*b->GetScale()+b->GetOffset();
                }
            }
            samples<<s;
        }
        ensure(valid>0,"剖面没有有效 LOS 样点");mean=my;if(sxx>0)slope=1000*sxy/sxx;
    }
    QByteArray exportCsv()const{
        QByteArray bytes=QByteArray::fromHex("efbbbf")+csv({"剖面","距离_m","X_m","Y_m","行","列","本地_mm","配对本地_mm","推算ASF_mm","配对差_mm","标准差_mm","有效数","配对数","范围内数","DEM_m","方式","间距_m","全宽_m","产品目录"});
        for(auto s:samples)bytes+=csv({name,num(s.distance),num(s.xy.x()),num(s.xy.y()),s.row?num(s.row):"",s.col?num(s.col):"",num(s.local),num(s.common),num(s.asf),num(s.delta),num(s.sd),num(s.count),num(s.paired),num(s.total),num(s.elevation),methodName(),num(step),num(width),dir});
        return bytes;
    }
};
}
