#pragma once
#include "services/registration/steps/TopsGeometry.h"
#include "dataaccess/annotation/SlcAnnotation.h"
#include "domain/QsarProduct.h"
#include <gdal_priv.h>
#include <gdalwarper.h>
#include <ogr_spatialref.h>
#include <memory>
#include <limits>
#include <complex>
#include <vector>
#include <algorithm>
#include <stdexcept>

namespace s1ifg {
using namespace tops;
constexpr double light=299792458.,tau=6.283185307179586;
using Z=std::complex<float>;
using D=std::complex<double>;
inline void check(bool ok,const char* msg){if(!ok) throw std::runtime_error(msg);}
using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
inline DS openRaster(const QString& path){
    DS d(static_cast<GDALDataset*>(GDALOpen(path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
    check(d && d->GetRasterCount()>0,"Cannot open raster. Check input path and GDAL ZIP support");
    return d;
}
inline qint64 micros(const QDateTime& t,int fraction){
    check(t.isValid(),"Missing UTC time");
    return t.toMSecsSinceEpoch()*1000+std::max(0,fraction);
}
struct Track {
    std::vector<double> times;
    std::vector<State> states;
    void add(qint64 epoch,qint64 t,State s) {
        const double sec=(t-epoch)*1e-6;
        check(times.empty() || sec>times.back(),"Non-monotonic orbit");
        times.push_back(sec);states.push_back(s);
    }
    bool operator()(double t,State& s) const {
        if(times.size()<2 || !(t>=times.front() && t<=times.back())) return false;
        auto it=std::lower_bound(times.begin()+1,times.end(),t);
        const size_t i=it-times.begin();
        const double dt=times[i]-times[i-1];
        s=hermite(states[i-1],states[i],dt,(t-times[i-1])/dt);
        return true;
    }
    bool locate(Vec p,double& t,double& range) const {
        // One Newton prediction over the scene, then local zero-Doppler iterations.
        State s;
        if(!(*this)(t,s) || !(s.vel.dot(s.vel)>1)) return false;
        t+=(p-s.pos).dot(s.vel)/s.vel.dot(s.vel);
        return project(p,[this](double u,State& v){return (*this)(u,v);},t,range);
    }
};
struct Scene {SlcAnnotation xml; QString master,slave,sw; int x=0; std::vector<int> y;};
struct Grid {
    int w=0,h=0,rx=0,ay=0;
    qint64 epoch=0;
    double r0=0,dr=0,dt=0,lambda=0;
    Track master,slave;
    double range(double x) const {return r0+dr*x;}
    double seconds(double y) const {return dt*y;}
    void init(std::vector<Scene>& scenes,int rg,int az,const QsarOrbitMeta& secondary,const QsarOrbitMeta& primary={}) {
        check(!scenes.empty() && rg>0 && az>0,"Invalid looks or empty swath list");
        rx=rg;ay=az;
        const auto& first=scenes.front().xml;
        dr=first.rangePixelSpacing;dt=first.azimuthTimeInterval;
        check(dr>0 && dt>0 && first.radarFrequency>0,"Invalid sampling metadata");
        lambda=light/first.radarFrequency;
        epoch=std::numeric_limits<qint64>::max();r0=1e12;
        for(auto& s:scenes) {
            auto& a=s.xml;
            check(!a.burstList.empty() && a.slantRangeTime>0 && a.linesPerBurst>0 &&
                  a.samplesPerBurst>0 && std::abs(a.rangePixelSpacing-dr)<1e-5 &&
                  std::abs(a.azimuthTimeInterval-dt)<1e-10,"Missing or incompatible IW annotation");
            r0=std::min(r0,a.slantRangeTime*light/2);
            const auto& b=a.burstList.first();
            epoch=std::min(epoch,micros(b.azimuthTime,b.subMsUs));
        }
        for(auto& s:scenes) {
            const auto& a=s.xml;
            const double x=(a.slantRangeTime*light/2-r0)/dr;
            s.x=qRound(x);
            check(std::abs(x-s.x)<0.05,"IW range sampling requires fractional resampling");
            w=std::max(w,(s.x+a.samplesPerBurst+rx-1)/rx);
            for(const auto& b:a.burstList) {
                check(b.subMsUs>=0 && b.firstValidSample.size()==a.linesPerBurst &&
                      b.lastValidSample.size()==a.linesPerBurst,"Incomplete burst timing or mask");
                double y=(micros(b.azimuthTime,b.subMsUs)-epoch)*1e-6/dt;
                check(std::abs(y-std::round(y))<0.05 && (s.y.empty() || qRound(y)>s.y.back()),
                      "IW time sampling requires fractional resampling");
                s.y.push_back(qRound(y));
                h=std::max(h,(s.y.back()+a.linesPerBurst+ay-1)/ay);
            }
        }
        check(w>0 && h>0 && qint64(w)*h<=70000000,"Radar grid too large. Increase multilook factors");
        check((primary.source=="precise")== (secondary.source=="precise"),"Mixed precision orbit pair");
        if(primary.source=="precise")check(!primary.stateVectors.empty() && !secondary.stateVectors.empty(),"Missing precise arc");
        if(!primary.stateVectors.empty()){
            for(const auto& v:primary.stateVectors)
                master.add(epoch,micros(v.utcTime,v.subMsUs),{{v.x,v.y,v.z},{v.vx,v.vy,v.vz}});
        }else for(const auto& v:first.orbitList)
            master.add(epoch,micros(v.utcTime,v.subMsUs),{{v.posX,v.posY,v.posZ},{v.velX,v.velY,v.velZ}});
        if(!secondary.stateVectors.isEmpty() && !master.times.empty()) {
            // The two time origins need only provide a nearby initial guess.
            const auto& midpoint=secondary.stateVectors[secondary.stateVectors.size()/2];
            const qint64 base=micros(midpoint.utcTime,midpoint.subMsUs)-qRound64(seconds(h*ay)*5e5);
            for(const auto& v:secondary.stateVectors)
                slave.add(base,micros(v.utcTime,v.subMsUs),{{v.x,v.y,v.z},{v.vx,v.vy,v.vz}});
        }
        State tmp;
        check(master(0,tmp) && master(seconds(h*ay),tmp),"Master orbit does not cover scene");
    }
};
struct Transform {
    OGRCoordinateTransformation* ptr=nullptr;
    ~Transform(){if(ptr) OCTDestroyCoordinateTransformation(ptr);}
    void init(OGRSpatialReference& a,OGRSpatialReference& b){
        a.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        b.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        ptr=OGRCreateCoordinateTransformation(&a,&b);
        check(ptr,"Cannot construct CRS transform. Check PROJ database");
    }
};
struct Map {
    int w=0,h=0,epsg=0;
    double gt[6]={};
    OGRSpatialReference crs;
    Transform toEarth,toMap;
    std::vector<float> heights;
    void init(const std::vector<Scene>& scenes,double step,const QString& dem) {
        OGRSpatialReference ll,ecef;
        check(ll.importFromEPSG(4326)==OGRERR_NONE && ecef.importFromEPSG(4978)==OGRERR_NONE,"Missing EPSG definitions");
        double lon=0,lat=0;int count=0;
        for(auto& s:scenes) for(auto& p:s.xml.geolocationGrid){lon+=p.longitude;lat+=p.latitude;++count;}
        check(count>0,"Missing master geolocation grid");
        epsg=(lat>=0?32600:32700)+std::clamp(int((lon/count+180)/6)+1,1,60);
        check(crs.importFromEPSG(epsg)==OGRERR_NONE,"Missing UTM projection");
        Transform fromLL;fromLL.init(ll,crs);toEarth.init(crs,ecef);toMap.init(ecef,crs);
        double xmin=1e20,xmax=-xmin,ymin=xmin,ymax=-xmin;
        for(auto& s:scenes) for(auto& p:s.xml.geolocationGrid) {
            double x=p.longitude,y=p.latitude;
            check(fromLL.ptr->Transform(1,&x,&y),"Invalid geolocation point");
            xmin=std::min(xmin,x);xmax=std::max(xmax,x);ymin=std::min(ymin,y);ymax=std::max(ymax,y);
        }
        const double pad=8000;
        gt[0]=std::floor((xmin-pad)/step)*step; gt[1]=step;
        gt[3]=std::ceil((ymax+pad)/step)*step; gt[5]=-step;
        w=int(std::ceil((xmax+pad-gt[0])/step));h=int(std::ceil((gt[3]-ymin+pad)/step));
        if(dem.isEmpty()){limit();return;}
        auto src=openRaster(dem);
        check(src->GetSpatialRef(),"DEM has no CRS");
        double a[6];
        // Reuse an existing scene-sized DEM grid if its resolution and coverage match.
        if(src->GetGeoTransform(a)==CE_None && src->GetSpatialRef()->IsSame(&crs) &&
           std::abs(a[1]-step)<1e-6 && std::abs(a[5]+step)<1e-6 && a[2]==0 && a[4]==0 &&
           a[0]<=xmin && a[3]>=ymax && a[0]+step*src->GetRasterXSize()>=xmax &&
           a[3]-step*src->GetRasterYSize()<=ymin && src->GetRasterXSize()<2*w && src->GetRasterYSize()<2*h) {
            std::copy(a,a+6,gt);w=src->GetRasterXSize();h=src->GetRasterYSize();
        }
        limit();
        auto drv=GetGDALDriverManager()->GetDriverByName("MEM");
        check(drv && src->GetRasterCount()==1,"Single-band DEM required");
        DS dst(drv->Create("",w,h,1,GDT_Float32,nullptr),GDALClose);
        check(dst && dst->SetSpatialRef(&crs)==CE_None && dst->SetGeoTransform(gt)==CE_None,"DEM grid failed");
        auto band=dst->GetRasterBand(1);
        band->SetNoDataValue(-9999);band->Fill(-9999);
        check(GDALReprojectImage(src.get(),nullptr,dst.get(),nullptr,GRA_Bilinear,0,0,nullptr,nullptr,nullptr)==CE_None,"DEM reprojection failed");
        heights.resize(size_t(w)*h);
        check(band->RasterIO(GF_Read,0,0,w,h,heights.data(),w,h,GDT_Float32,0,0)==CE_None,"DEM read failed");
    }
    void limit()const {check(w>0 && h>0 && qint64(w)*h<=85000000,"Map too large. Increase azimuth looks");}
    static bool valid(double z){return z>=-500 && z<=9000;}
    bool sample(Vec p,double& z) const {
        double x=p.x,y=p.y,e=p.z;
        if(!toMap.ptr->Transform(1,&x,&y,&e)) return false;
        double u=(x-gt[0])/gt[1]-0.5,v=(y-gt[3])/gt[5]-0.5;
        if(!(u>=0 && v>=0 && u<w-1 && v<h-1))return false;
        int i=int(u),j=int(v);
        u-=i;v-=j;z=0;
        for(int b=0;b<2;++b)for(int a=0;a<2;++a){
            double height=heights[(j+b)*w+i+a];
            if(!valid(height))return false;
            z+=height*(a?u:1-u)*(b?v:1-v);
        }
        return true;
    }
};
}
