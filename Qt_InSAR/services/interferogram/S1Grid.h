#pragma once
#include "domain/params/InterferogramParams.h"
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
    QJsonObject gridReport;
    bool restrictArea=false;
    void center(int col,int row,double& x,double& y)const{
        x=gt[0]+(col+.5)*gt[1]+(row+.5)*gt[2];
        y=gt[3]+(col+.5)*gt[4]+(row+.5)*gt[5];
    }
    void checkRow(int row,std::vector<double>& lon,std::vector<double>& lat,std::vector<int>& valid)const{
        lon.resize(w);lat.resize(w);valid.assign(w,0);
        for(int i=0;i<w;++i)center(i,row,lon[i],lat[i]);
        check(toGeographic.ptr->Transform(w,lon.data(),lat.data(),nullptr,valid.data()),"地图格网反算失败");
        for(int i=0;i<w;++i){
            check(valid[i]&&spatial::validDegrees({lon[i],lat[i]}),"地图格网反算存在无效点");
            valid[i]=!restrictArea||spatial::inArea(area,{lon[i],lat[i]});
        }
    }
    std::unique_ptr<TerrainGrid> terrain;
    void init(const std::vector<Scene>& scenes,double step,const QString& dem,const TerrainProfile& profile={},
              const InterferogramParams& params={}) {
        terrain.reset();gridReport={};crs.Clear();std::fill(gt,gt+6,0.);
        OGRSpatialReference ll,ecef;
        check(ll.importFromEPSG(4326)==OGRERR_NONE && ecef.importFromEPSG(4978)==OGRERR_NONE,"Missing EPSG definitions");
        epsg=w=h=0;footprint={};
        check(!scenes.empty()&&std::isfinite(step)&&step>0,"子条带或输出格网间距无效");
        for(const auto& scene:scenes){
            check(!scene.xml.geolocationGrid.isEmpty(),"子条带缺少定位网格");
            for(const auto& point:scene.xml.geolocationGrid)footprint.add(point.longitude,point.latitude);
        }
        const double meridian=(footprint.west+footprint.east)*.5;
        const int zone=std::clamp(int(std::floor((meridian+180)/6))+1,1,60);
        const bool crosses=footprint.west<zone*6-186||footprint.east>zone*6-180;
        QString policy=params.gridMode;
        if(policy=="auto")policy=crosses?"local":"utm";
        else check(QStringList{"epsg","local","dem","asf"}.contains(policy),"未知输出格网模式");
        const bool inherit=policy=="dem"||policy=="asf";
        QString reference,pixelRegistration="Area";
        double inverse[6]={};
        if(inherit){
            reference=policy=="dem"?dem:params.gridReference;
            check(!reference.isEmpty(),"请指定参考栅格文件");
            auto d=openRaster(reference);
            if(const auto* meta=d->GetMetadataItem("AREA_OR_POINT"))pixelRegistration=QString::fromUtf8(meta);
            check(d->GetSpatialRef()&&d->GetGeoTransform(gt)==CE_None,"参考影像缺少坐标系或仿射参数");
            crs=*d->GetSpatialRef();
            // Pixel geometry inherits only the horizontal CRS, never a DEM height datum.
            if(crs.IsCompound())check(crs.StripVertical()==OGRERR_NONE,"无法分离参考格网水平参考");
            if(crs.GetAxesCount()==3)check(crs.DemoteTo2D(nullptr)==OGRERR_NONE,"无法提取二维参考");
            if(QString::fromLatin1(crs.GetAuthorityName(nullptr))=="EPSG")
                epsg=QString::fromLatin1(crs.GetAuthorityCode(nullptr)).toInt();
            w=d->GetRasterXSize();h=d->GetRasterYSize();
            check(w>0&&h>0&&qint64(w)*h<=85000000,"参考格网超过 8500 万像元，请使用更小的参考范围");
            for(double v:gt)check(std::isfinite(v),"参考格网仿射参数非有限值");
            check(GDALInvGeoTransform(gt,inverse),"参考格网仿射变换不可逆");
        }else if(policy=="local"){
            check(crs.SetProjCS("Sentinel-1 local Transverse Mercator")==OGRERR_NONE&&
                crs.SetWellKnownGeogCS("WGS84")==OGRERR_NONE&&
                crs.SetTM(0,meridian,1.,500000.,footprint.south<0?10000000.:0.)==OGRERR_NONE&&
                crs.SetLinearUnits("metre",1.)==OGRERR_NONE,"无法创建场景中心横轴墨卡托投影");
        }else{
            epsg=policy=="utm"?footprint.select():params.gridEpsg;
            check(epsg>0&&crs.importFromEPSG(epsg)==OGRERR_NONE&&crs.IsProjected()&&
                std::abs(crs.GetLinearUnits()-1)<1e-10,"请指定以米为单位的二维投影 EPSG");
        }
        toGeographic.init(crs,ll);
        area=spatial::ReferenceModel::describe(&crs,spatial::Role::Calculation,spatial::Origin::Task);
        check(area.horizontal()&&area.dimensions==2&&!area.compound,"不支持的格网水平坐标系");
        restrictArea=!inherit&&policy!="local";
        check(!restrictArea||area.hasArea,"无法核验投影适用范围");
        Transform fromLL;fromLL.init(ll,crs);OGRSpatialReference spatial3d(crs);
        check(spatial3d.PromoteTo3D(nullptr)==OGRERR_NONE,"Cannot attach ellipsoidal height");
        toEarth.init(spatial3d,ecef);toMap.init(ecef,spatial3d);
        double xmin=1e20,xmax=-xmin,ymin=xmin,ymax=-xmin,maxDistortion=0;
        bool overlap=false;
        int outside=0;
        for(const auto& s:scenes){
            double umin=1e20,umax=-umin,vmin=umin,vmax=-umin;
            for(const auto& p:s.xml.geolocationGrid){
                double x=p.longitude,y=p.latitude;
                if(area.hasArea&&!spatial::inArea(area,{x,y}))++outside;
                check(!restrictArea||outside==0,"定位点超出目标 EPSG 适用范围，请改用自动或局部横轴墨卡托");
                int ok=0;
                check(fromLL.ptr->Transform(1,&x,&y,nullptr,&ok)&&ok&&std::isfinite(x)&&std::isfinite(y),"定位点投影失败");
                if(inherit){
                    double u,v;GDALApplyGeoTransform(inverse,x,y,&u,&v);
                    umin=std::min(umin,u);umax=std::max(umax,u);vmin=std::min(vmin,v);vmax=std::max(vmax,v);
                }
                if(policy=="local"){
                    // Scale over a short parallel arc on the WGS84 ellipsoid.
                    constexpr double delta=1e-5;
                    double x1=p.longitude+delta,y1=p.latitude;
                    check(fromLL.ptr->Transform(1,&x1,&y1,nullptr,&ok)&&ok,"局部投影变形检查失败");
                    double phi=p.latitude*tau/360.,sn=std::sin(phi);
                    double arc=6378137.*std::cos(phi)*delta*tau/360./std::sqrt(1-.0066943799901413165*sn*sn);
                    double error=std::abs(std::hypot(x1-x,y1-y)/arc-1.);
                    check(error<=.0025,"局部横轴墨卡托采样尺度偏差超过 0.25%，请分区处理");
                    maxDistortion=std::max(maxDistortion,error);
                }
                xmin=std::min(xmin,x);xmax=std::max(xmax,x);ymin=std::min(ymin,y);ymax=std::max(ymax,y);
            }
            if(inherit&&umin<w&&umax>0&&vmin<h&&vmax>0)overlap=true;
        }
        bool snapped=false;
        if(inherit){
            check(overlap,"参考格网与所选子条带定位点包围盒不相交");
        }else{
            const double pad=8000;
            gt[0]=std::floor((xmin-pad)/step)*step; gt[1]=step;
            gt[3]=std::ceil((ymax+pad)/step)*step; gt[5]=-step;
            const double cols=std::ceil((xmax+pad-gt[0])/step),rows=std::ceil((gt[3]-ymin+pad)/step);
            check(cols>0&&rows>0&&cols*rows<=85000000,"输出格网超出 8500 万像元预算，请增大方位向多视数");
            w=int(cols);h=int(rows);
            if(policy=="utm"&&!dem.isEmpty()){
                auto src=openRaster(dem);
                double a[6];
                if(src->GetSpatialRef()&&src->GetGeoTransform(a)==CE_None&&src->GetSpatialRef()->IsSame(&crs)&&
                   std::abs(a[1]-step)<1e-6&&std::abs(a[5]+step)<1e-6&&a[2]==0&&a[4]==0&&
                   a[0]<=xmin&&a[3]>=ymax&&a[0]+step*src->GetRasterXSize()>=xmax&&
                   a[3]-step*src->GetRasterYSize()<=ymin&&src->GetRasterXSize()<2*w&&src->GetRasterYSize()<2*h){
                    std::copy(a,a+6,gt);w=src->GetRasterXSize();h=src->GetRasterYSize();snapped=true;
                }
            }
        }
        limit();
        QJsonArray affine;for(double value:gt)affine.append(value);
        gridReport={{"policy",policy},{"requestedMode",params.gridMode},{"epsg",epsg},{"points",footprint.count},
            {"west",footprint.west},{"east",footprint.east},{"south",footprint.south},{"north",footprint.north},
            {"crossesZones",crosses},{"reference",reference},{"pixelRegistration",pixelRegistration},{"width",w},{"height",h},{"wkt",area.declaration.nativeWkt},
            {"geoTransform",affine},{"geotransform",affine},{"autoSnappedToDEM",snapped},
            {"outsideAreaPoints",outside},{"restrictArea",restrictArea}};
        if(policy=="utm")gridReport["centralMeridianDeg"]=zone*6-183;
        if(policy=="local"){
            gridReport["centralMeridianDeg"]=meridian;
            gridReport["maxSampledScaleError"]=maxDistortion;
        }
        if(dem.isEmpty())return;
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
