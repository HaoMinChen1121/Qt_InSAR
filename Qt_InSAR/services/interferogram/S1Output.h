#pragma once
#include "S1Radar.h"
#include "algorithms/GoldsteinFilter.h"
#include "domain/params/InterferogramParams.h"
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSaveFile>
#include <QColor>
namespace s1ifg {
inline DS create(const QString& file,int w,int h,GDALDataType type,Map* map,int bands=1){
    auto drv=GetGDALDriverManager()->GetDriverByName("GTiff");
    check(drv,"Missing GeoTIFF driver");
    DS dst(drv->Create(file.toUtf8().constData(),w,h,bands,type,nullptr),GDALClose);
    check(bool(dst),"Cannot create interferogram output");
    if(map)check(dst->SetSpatialRef(&map->crs)==CE_None && dst->SetGeoTransform(map->gt)==CE_None,"Cannot write map grid");
    if(bands==1)check(dst->GetRasterBand(1)->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None,"Cannot set NoData");
    return dst;
}
inline void write(GDALDataset* d,int row,int h,void* data,GDALDataType type,int band=1) {
    int w=d->GetRasterXSize();
    check(d->GetRasterBand(band)->RasterIO(GF_Write,0,row,w,h,data,w,h,type,0,0)==CE_None,"GeoTIFF write failed");
}
inline void finish(DS& d){
    CPLErrorReset(); d.reset();
    check(CPLGetLastErrorType()<CE_Failure,"GeoTIFF flush failed");
}
struct Pixel {float coherence=-9999,phase=-9999,concentration=-9999;};
inline Pixel interpolate(const Grid& g,const Products& data,const std::vector<Z>& filtered,double x,double y){
    if(!(x>=0 && y>=0 && x<g.w-1 && y<g.h-1))return {};
    int i=int(x),j=int(y);
    if(data.coh[qRound(y)*g.w+qRound(x)]<0)return {};
    double weight=0,c=0,m=0;
    D ph{};
    for(int v=0;v<=1;++v)for(int u=0;u<=1;++u){
        int idx=(j+v)*g.w+i+u;
        if(data.coh[idx]<0)continue;
        const double w=(u?x-i:1-(x-i))*(v?y-j:1-(y-j));
        c+=w*data.coh[idx];m+=w*data.concentration[idx];weight+=w;
        ph+=w*D(filtered[idx]);
    }
    if(weight<0.5)return {};
    return {float(c/weight),std::abs(ph)>0?float(std::arg(ph)):-9999.f,float(m/weight)};
}
inline int geocode(const Grid& g,Map& map,const Products& data,const std::vector<Z>& filtered,
                   const QString& base,bool color,const Progress& progress) {
    const int w=map.w,h=map.h;
    auto coh=create(base+"_corr.tif",w,h,GDT_Float32,&map);
    auto phase=create(base+"_wrapped_phase.tif",w,h,GDT_Float32,&map);
    auto concentration=create(base+"_phase_concentration.tif",w,h,GDT_Float32,&map);
    DS rgb(nullptr,GDALClose);
    if(color) {
        rgb=create(base+"_color.tif",w,h,GDT_Byte,&map,4);
        for(int k=1;k<=4;++k)rgb->GetRasterBand(k)->SetColorInterpretation(GDALColorInterp(GCI_RedBand+k-1));
    }
    std::vector<double> x(w),y(w),z(w);
    std::vector<float> c(w),p(w),m(w);
    std::vector<unsigned char> rgba(w*4);
    int valid=0;
    for(int j=0;j<h;++j) {
        if(j%32==0)progress(100*j/h,"Range-Doppler");
        for(int i=0;i<w;++i){
            x[i]=map.gt[0]+(i+0.5)*map.gt[1];y[i]=map.gt[3]+(j+0.5)*map.gt[5];
            z[i]=map.heights.empty()?0:map.heights[j*w+i];
            if(!Map::valid(z[i]))z[i]=0;
        }
        check(map.toEarth.ptr->Transform(w,x.data(),y.data(),z.data()),"UTM to ECEF failed");
        for(int i=0;i<w;++i) {
            double t=g.seconds(g.h*g.ay*0.5),r=0;
            Pixel v;
            if((map.heights.empty() || Map::valid(map.heights[j*w+i])) &&
               g.master.locate({x[i],y[i],z[i]},t,r)) {
                v=interpolate(g,data,filtered,((r-g.r0)/g.dr+0.5)/g.rx-0.5,(t/g.dt+0.5)/g.ay-0.5);
            }
            c[i]=v.coherence;p[i]=v.phase;m[i]=v.concentration;
            valid+=c[i]>=0;
            if(color){
                QColor col=v.phase==-9999 ? QColor(0,0,0,0) :
                    QColor::fromHsvF(std::clamp(double(v.phase)/tau+0.5,0.,1.),0.92,0.2+0.8*c[i]);
                rgba[i]=col.red();rgba[i+w]=col.green();rgba[i+2*w]=col.blue();rgba[i+3*w]=col.alpha();
            }
        }
        write(coh.get(),j,1,c.data(),GDT_Float32);write(phase.get(),j,1,p.data(),GDT_Float32);
        write(concentration.get(),j,1,m.data(),GDT_Float32);
        if(color)for(int k=0;k<4;++k)write(rgb.get(),j,1,rgba.data()+k*w,GDT_Byte,k+1);
    }
    check(valid>0,"Empty geocoded output. Check DEM coverage, orbit and time");
    finish(coh);finish(phase);finish(concentration);if(color)finish(rgb);
    return valid;
}
inline void saveReport(const QString& file,const QJsonObject& root) {
    QSaveFile out(file);
    auto bytes=QJsonDocument(root).toJson();
    check(out.open(QIODevice::WriteOnly) && out.write(bytes)==bytes.size() && out.commit(),"Cannot write geometry report");
}
inline QJsonObject process(std::vector<Scene> scenes,const QString& pol,const QString& dir,
                            QsarProduct& out,const InterferogramParams& params,const Progress& progress){
    std::sort(scenes.begin(),scenes.end(),[](const Scene& a,const Scene& b){return a.sw<b.sw;});
#if !__has_include(<fftw3.h>)
    check(false,"S1 IW requires FFTW3f headers at build time");
#endif
    Grid g;g.init(scenes,params.rangeLooks,params.azimuthLooks,out.metadata.orbitSlave);
    check(!params.enableDifferential || (params.enableFlatEarth && !params.demPath.isEmpty()),
          "Differential mode requires flat-earth removal and an ellipsoidal DEM");
    check(!params.enableFlatEarth || g.slave.times.size()>=2,"Missing secondary orbit in registered QSAR");
    Map map;map.init(scenes,20.*g.ay,params.demPath);
    QJsonArray swaths;
    Products products;
    {
        std::vector<Cell> cells(size_t(g.w)*g.h);
        for(size_t k=0;k<scenes.size();++k) {
            const auto& s=scenes[k];
            QJsonArray offsets;for(auto y:s.y)offsets.append(y);
            swaths.append(QJsonObject{{"iw",s.sw},{"firstColumn",s.x},{"burstFirstRows",offsets}});
            accumulate(s,g,map,params.enableFlatEarth,params.enableDifferential,cells,
                [&](int pct,QString what){progress(int((75*k+0.75*pct)/scenes.size()),what);});
        }
        products.compute(g,cells);
    }
    progress(76,"Multilook");
    const QString radar="radar/S1_"+pol,geo="geocoded/S1_"+pol;
    auto raster=[&](QString name,void* data,GDALDataType type){
        auto ds=create(dir+"/"+name,g.w,g.h,type,nullptr);
        write(ds.get(),0,g.h,data,type);finish(ds);
    };
    raster(radar+"_ifg.tif",products.ifg.data(),GDT_CFloat32);
    raster(radar+"_coh.tif",products.coh.data(),GDT_Float32);
    {
        std::vector<float> phase(products.ifg.size(),-9999.f);
        for(size_t i=0;i<phase.size();++i)
            if(products.ifg[i]!=Z{})phase[i]=std::arg(products.ifg[i]);
        raster(radar+"_phase.tif",phase.data(),GDT_Float32);
    }
    auto filtered=sar::goldsteinFilter(products.ifg.data(),g.w,g.h,0.6,32,5,4096);
    check(filtered.size()==products.ifg.size(),"Goldstein filter failed");
    const int valid=geocode(g,map,products,filtered,dir+"/"+geo,params.enableVisualization,
        [&](int pct,QString what){progress(80+pct/5,what);});
    auto band=[&](QString name,QString type,bool visible,bool projected=true){
        QsarBand b;b.subSwath="IW";b.polarization=pol;b.layerType=type;b.file=name;b.defaultVisible=visible;
        b.width=projected?map.w:g.w;b.height=projected?map.h:g.h;
        if(!projected){b.ifgFile=radar+"_ifg.tif";b.cohFile=radar+"_coh.tif";
            b.phaseFile=radar+"_phase.tif";
            if(params.enableDifferential){b.diffFile=b.ifgFile;b.diffPhaseFile=b.phaseFile;}
            else if(params.enableFlatEarth){b.flatFile=b.ifgFile;b.flatPhaseFile=b.phaseFile;}
        }
        out.bands.append(b);
    };
    bool show=pol=="VV" || out.bands.isEmpty();
    band(radar+"_ifg.tif","complex",false,false);
    if(params.enableVisualization)band(geo+"_color.tif","phase_color",show);
    band(geo+"_corr.tif","coherence",show);
    band(geo+"_wrapped_phase.tif","phase",false);
    band(geo+"_phase_concentration.tif","phase_concentration",false);

    band(radar+"_coh.tif","coherence",false,false);
    QJsonObject record{{"polarization",pol},{"swaths",swaths},{"rangeLooks",g.rx},{"azimuthLooks",g.ay},
        {"radarWidth",g.w},{"radarHeight",g.h},{"firstUtcUs",QString::number(g.epoch)},
        {"firstRangeM",g.r0},{"fullResRangeSpacingM",g.dr},{"fullResLineSec",g.dt},
        {"phaseReference",params.enableDifferential?"DEM":params.enableFlatEarth?"ellipsoid":"none"},
        {"terrainGeocoding",!map.heights.empty()},{"epsg",map.epsg},{"mapWidth",map.w},{"mapHeight",map.h},
        {"geotransform",QJsonArray{map.gt[0],map.gt[1],0,map.gt[3],0,map.gt[5]}},
        {"validMapPixels",valid},{"meanRadarCoherence",products.mean},{"validRadarCells",products.valid}};
    if(show)out.metadata.quality.meanCoherence=products.mean;
    qDebug()<<"[S1-IFG]"<<record;
    return record;
}
}
