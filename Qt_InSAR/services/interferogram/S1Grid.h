#pragma once
#include "domain/spatial/UtmFootprint.h"
#include "algorithms/TerrainGrid.h"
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
        check((primary.source=="restituted")== (secondary.source=="restituted"),"Mixed RESORB pair");
        if(primary.source=="precise" || primary.source=="restituted")check(!primary.stateVectors.empty() && !secondary.stateVectors.empty(),"Missing precise arc");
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
        if(ptr)OCTDestroyCoordinateTransformation(ptr);
        ptr=nullptr;
        OGRCoordinateTransformationOptions options;
        check(options.SetBallparkAllowed(false)&&options.SetOnlyBest(true),"Strict CRS operation unavailable");
        ptr=OGRCreateCoordinateTransformation(&a,&b,options);
        check(ptr,"Cannot construct CRS transform. Check PROJ database");
    }
};
struct Map {
    int w=0,h=0,epsg=0;
    double gt[6]={};
    OGRSpatialReference crs;
    Transform toEarth,toMap,toGeographic;
    spatial::UtmFootprint footprint;
    spatial::ReferenceModel area;
    void checkRow(int row,std::vector<double>& lon,std::vector<double>& lat,std::vector<int>& valid)const{
        lon.resize(w);lat.resize(w);valid.assign(w,0);
        for(int i=0;i<w;++i){
            lon[i]=gt[0]+(i+.5)*gt[1];lat[i]=gt[3]+(row+.5)*gt[5];
        }
        check(toGeographic.ptr->Transform(w,lon.data(),lat.data(),nullptr,valid.data()),"UTM 格网反算失败");
        for(int i=0;i<w;++i){
            check(valid[i]&&std::isfinite(lon[i])&&std::isfinite(lat[i]),"UTM 格网反算存在无效点");
            valid[i]=spatial::inArea(area,{lon[i],lat[i]});
        }
    }
    std::unique_ptr<TerrainGrid> terrain;
    void init(const std::vector<Scene>& scenes,double step,const QString& dem,const TerrainProfile& profile={}) {
        terrain.reset();
        OGRSpatialReference ll,ecef;
        check(ll.importFromEPSG(4326)==OGRERR_NONE && ecef.importFromEPSG(4978)==OGRERR_NONE,"Missing EPSG definitions");
        epsg=w=h=0;footprint={};
        check(std::isfinite(step)&&step>0,"无效的 UTM 格网间距");
        for(const auto& scene:scenes){
            check(!scene.xml.geolocationGrid.isEmpty(),"子条带缺少定位网格");
            for(const auto& point:scene.xml.geolocationGrid)footprint.add(point.longitude,point.latitude);
        }
        epsg=footprint.select();
        check(crs.importFromEPSG(epsg)==OGRERR_NONE,"Missing UTM projection");
        area=spatial::ReferenceModel::describe(&crs,spatial::Role::Calculation,spatial::Origin::Task);
        check(area.horizontal()&&area.hasArea,"无法核验 UTM 适用范围");
        toGeographic.init(crs,ll);
        Transform fromLL;fromLL.init(ll,crs);OGRSpatialReference spatial3d(crs);
        check(spatial3d.PromoteTo3D(nullptr)==OGRERR_NONE,"Cannot attach ellipsoidal height");
        toEarth.init(spatial3d,ecef);toMap.init(ecef,spatial3d);
        double xmin=1e20,xmax=-xmin,ymin=xmin,ymax=-xmin;
        for(auto& s:scenes) for(auto& p:s.xml.geolocationGrid) {
            double x=p.longitude,y=p.latitude;
            check(spatial::inArea(area,{x,y}),"定位点超出目标 EPSG 适用范围");
            int ok=0;
            check(fromLL.ptr->Transform(1,&x,&y,nullptr,&ok)&&ok&&std::isfinite(x)&&std::isfinite(y),"Invalid geolocation point");
            xmin=std::min(xmin,x);xmax=std::max(xmax,x);ymin=std::min(ymin,y);ymax=std::max(ymax,y);
        }
        const double pad=8000;
        gt[0]=std::floor((xmin-pad)/step)*step; gt[1]=step;
        gt[3]=std::ceil((ymax+pad)/step)*step; gt[5]=-step;
        const double cols=std::ceil((xmax+pad-gt[0])/step),rows=std::ceil((gt[3]-ymin+pad)/step);
        check(cols>0&&rows>0&&cols*rows<=85000000,"UTM 格网超出 8500 万像元预算，请增大方位向多视数");
        w=int(cols);h=int(rows);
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
        terrain=std::make_unique<TerrainGrid>();
        if(!terrain->open(dem,profile,&crs)){
            if(terrain->coverage()["status"]=="disjoint")throw std::runtime_error("改正格网与 DEM 采样范围不相交，请更换格网");
            throw std::runtime_error("高程文件、垂直基准或改正格网无效，请检查模型、方向及本机核对状态");
        }
    }
    void limit()const {check(w>0 && h>0 && qint64(w)*h<=85000000,"Map too large. Increase azimuth looks");}
    bool sample(Vec p,double& z) const {
        return terrain && terrain->sample(p.x,p.y,p.z,z);
    }
};
}
