#include "core/Utilities/Version.h"
#pragma once
#include "sensors/Sentinel1/TOPS/S1Radar.h"
#include "services/Interferometry/MapPreflight.h"
#include "domain/spatial/InheritedGrid.h"
#include "algorithms/Filtering/GoldsteinFilter.h"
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
    if(map && map->gridReport["pixelRegistration"]=="Point")
        check(dst->SetMetadataItem("AREA_OR_POINT","Point")==CE_None,"Cannot write pixel registration");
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
struct MapStats {
    int demMissing=0,projectionFailed=0,offGrid=0,noSupport=0;
    double corrSum=0,cohSum=0;
};
inline int geocode(const Grid& g,Map& map,const Products& data,const std::vector<Z>& filtered,
                   const QString& base,bool color,MapStats& stats,const Progress& progress,const Reference& ref) {
    const int w=map.w,h=map.h;
    auto mask=create(base+"_validity.tif",w,h,GDT_Byte,&map);
    std::vector<unsigned char> reason(w);
    auto lookup=create(base+"_radar_index.tif",w,h,GDT_Int32,&map);
    check(lookup->SetMetadataItem("RADAR_SHAPE",QString("%1x%2").arg(g.w).arg(g.h).toUtf8().constData())==CE_None,"Cannot write lookup dimensions");
    auto offset=create(base+"_radar_offset.tif",w,h,GDT_Int16,&map,2);
    check(offset->SetMetadataItem("RADAR_SHAPE",lookup->GetMetadataItem("RADAR_SHAPE"))==CE_None,"Offset shape write failed");
    std::vector<short> ox(w),oy(w);
    std::vector<int> index(w);
    auto coh=create(base+"_coherence.tif",w,h,GDT_Float32,&map);
    auto phase=create(base+"_wrapped_phase.tif",w,h,GDT_Float32,&map);
    auto concentration=create(base+"_corr.tif",w,h,GDT_Float32,&map);
    DS prior(nullptr,GDALClose),remaining(nullptr,GDALClose);
    std::vector<float> oldRow(w),newRow(w);
    if(ref.terrain){
        prior=create(base+"_topo_before_rad.tif",w,h,GDT_Float32,&map);
        remaining=create(base+"_topo_after_rad.tif",w,h,GDT_Float32,&map);
    }
    DS rgb(nullptr,GDALClose);
    if(color) {
        rgb=create(base+"_color.tif",w,h,GDT_Byte,&map,4);
        for(int k=1;k<=4;++k)rgb->GetRasterBand(k)->SetColorInterpretation(GDALColorInterp(GCI_RedBand+k-1));
    }
    std::vector<double> x(w),y(w),z(w);
    std::vector<unsigned char> have(w);
    std::vector<double> lon,lat;
    std::vector<int> within,earthOk(w);
    std::vector<float> c(w),p(w),m(w);
    std::vector<unsigned char> rgba(w*4);
    int valid=0;
    for(int j=0;j<h;++j) {
        map.checkRow(j,lon,lat,within);
        std::fill(index.begin(),index.end(),0);
        if(j%32==0)progress(100*j/h,"Range-Doppler");
        for(int i=0;i<w;++i){
            map.center(i,j,x[i],y[i]);
            z[i]=0;
            have[i]=within[i]&&(!map.terrain || map.terrain->mapHeight(x[i],y[i],z[i]));
            if(!have[i])z[i]=0;
        }
        check(!map.terrain || !map.terrain->failed(),"DEM tile read failed");
        check(map.toEarth.ptr->Transform(w,x.data(),y.data(),z.data(),earthOk.data()),"Map to ECEF failed");
        for(int i=0;i<w;++i) {
            double t=g.seconds(g.h*g.ay*0.5),r=0;
            ox[i]=oy[i]=0;
            Pixel v;
            if(!within[i]||!earthOk[i]||!std::isfinite(x[i])||!std::isfinite(y[i])||!std::isfinite(z[i])){
                ++stats.projectionFailed;reason[i]=3;
            }
            else if(!have[i]){++stats.demMissing;reason[i]=2;}
            else if(!g.master.locate({x[i],y[i],z[i]},t,r)){++stats.projectionFailed;reason[i]=3;}
            else {
                const double u=((r-g.r0)/g.dr+0.5)/g.rx-0.5, row=(t/g.dt+0.5)/g.ay-0.5;
                if(!(u>=0 && row>=0 && u<g.w-1 && row<g.h-1)){++stats.offGrid;reason[i]=4;}
                else {
                    v=interpolate(g,data,filtered,u,row);
                    if(v.coherence<0){++stats.noSupport;reason[i]=5;}
                    else {ox[i]=short(std::lround((u-int(u+.5))*32768));
                        oy[i]=short(std::lround((row-int(row+.5))*32768));
                        index[i]=1+int(row+.5)*g.w+int(u+.5);
                        reason[i]=1;stats.cohSum+=v.coherence;stats.corrSum+=v.concentration;}
                }
            }
            c[i]=v.coherence;p[i]=v.phase;m[i]=v.concentration;
            valid+=c[i]>=0;
            if(color){
                QColor col=v.phase==-9999 ? QColor(0,0,0,0) :
                    QColor::fromHsvF(std::clamp(double(v.phase)/tau+0.5,0.,1.),0.92,0.2+0.8*c[i]);
                rgba[i]=col.red();rgba[i+w]=col.green();rgba[i+2*w]=col.blue();rgba[i+3*w]=col.alpha();
            }
        }
        if(ref.terrain){
            // Approximate cell-level QA at the nearest valid multilook centre.
            for(int i=0;i<w;++i){
                oldRow[i]=newRow[i]=-9999;
                if(reason[i]!=1 || index[i]<=0)continue;
                const int id=index[i]-1;
                const int col=((id%g.w)*g.rx+g.rx/2)/Reference::dx;
                const int row=((id/g.w)*g.ay+g.ay/2)/Reference::dy;
                const auto k=size_t(row)*ref.w+col;
                oldRow[i]=ref.before[k];newRow[i]=ref.after[k];
            }
            write(prior.get(),j,1,oldRow.data(),GDT_Float32);
            write(remaining.get(),j,1,newRow.data(),GDT_Float32);
        }
        write(offset.get(),j,1,ox.data(),GDT_Int16,1);
        write(offset.get(),j,1,oy.data(),GDT_Int16,2);
        write(lookup.get(),j,1,index.data(),GDT_Int32);
        write(mask.get(),j,1,reason.data(),GDT_Byte);
        write(coh.get(),j,1,c.data(),GDT_Float32);write(phase.get(),j,1,p.data(),GDT_Float32);
        write(concentration.get(),j,1,m.data(),GDT_Float32);
        if(color)for(int k=0;k<4;++k)write(rgb.get(),j,1,rgba.data()+k*w,GDT_Byte,k+1);
    }
    check(valid>0,"Empty geocoded output. Check DEM coverage, orbit and time");
    if(ref.terrain){finish(prior);finish(remaining);}
    finish(offset);finish(lookup);finish(mask);finish(coh);finish(phase);finish(concentration);if(color)finish(rgb);
    return valid;
}
inline void saveReport(const QString& file,const QJsonObject& root) {
    QSaveFile out(file);
    auto bytes=QJsonDocument(root).toJson();
    check(out.open(QIODevice::WriteOnly) && out.write(bytes)==bytes.size() && out.commit(),"Cannot write geometry report");
}
inline QJsonObject process(std::vector<Scene> scenes,const std::vector<Scene>& gridScenes,const QString& pol,const QString& dir,
                            QsarProduct& out,const InterferogramParams& params,const Progress& progress){
    std::sort(scenes.begin(),scenes.end(),[](const Scene& a,const Scene& b){return a.sw<b.sw;});
#if !__has_include(<fftw3.h>)
    check(false,"S1 IW requires FFTW3f headers at build time");
#endif
    Grid g;g.init(scenes,params.rangeLooks,params.azimuthLooks,out.metadata.orbitSlave,out.metadata.orbitMaster);
    qDebug()<<"[S1-IFG] orbit"<<out.metadata.orbitMaster.source<<out.metadata.orbitMaster.orbitFile<<out.metadata.orbitSlave.orbitFile;
    if(out.metadata.orbitMaster.source=="restituted")progress(0,"RESORB pair from RegisteredSLC");
    else if(out.metadata.orbitMaster.source!="precise")progress(0,"No POEORB in RegisteredSLC. Re-register with EOF for precise geometry.");
    check(!params.enableDifferential || (params.enableFlatEarth && !params.demPath.isEmpty()),
          "Differential mode requires flat-earth removal and an ellipsoidal DEM");
    check(!params.enableFlatEarth || g.slave.times.size()>=2,"Missing secondary orbit in registered QSAR");
    check(params.demPath.isEmpty()||params.terrainProfile.ready(),"请先在 DEM / DSM 中确认高程单位、垂直基准及改正格网");
    Map map;map.init(gridScenes,20.*g.ay,params.demPath,params.terrainProfile,params);
    map.gridReport["mode"]=params.gridMode;
    progress(0,QStringLiteral("输出格网 %1 · %2 · %3 × %4 · %5 个定位点")
        .arg(map.gridReport["policy"].toString()).arg(map.epsg?QString("EPSG:%1").arg(map.epsg):QStringLiteral("自定义 CRS"))
        .arg(map.w).arg(map.h).arg(map.footprint.count));
    auto preflight=heightPreflight(map,params.demPath);
    if(map.terrain)progress(0,QStringLiteral("DEM 抽检 %1/%2 · %3 · %4")
        .arg(preflight["usable"].toInt()).arg(preflight["samples"].toInt()).arg(preflight["conversion"].toString())
        .arg(preflight["status"]=="sampled"?QStringLiteral("抽检通过"):QStringLiteral("覆盖待核验，缺失高程不参与计算")));
    const QString diag="diagnostics/S1_"+pol;
    check(QDir(dir).mkpath("diagnostics"),"Cannot create diagnostics");
    Reference ref{g,map,params.enableFlatEarth,params.enableDifferential};
    ref.build([&](int pct,QString what){progress(pct/4,what);});
    if(ref.enabled){
        auto saveGrid=[&](QString suffix,void* values,GDALDataType type){
            auto ds=create(dir+"/"+diag+suffix,ref.w,ref.h,type,nullptr);
            write(ds.get(),0,ref.h,values,type);finish(ds);
        };
        auto model=[&](QString suffix,const std::vector<double>& values){
            std::vector<float> phase(values.size());
            for(size_t i=0;i<phase.size();++i)phase[i]=std::isfinite(values[i])?float(values[i]):-9999.f;
            saveGrid(suffix,phase.data(),GDT_Float32);
        };
        model("_simulated_flat_phase.tif",ref.flat);
        if(ref.terrain)model("_simulated_topo_phase.tif",ref.topo);
        if(ref.terrain){
            saveGrid("_topo_before_rad.tif",ref.before.data(),GDT_Float32);
            saveGrid("_topo_after_rad.tif",ref.after.data(),GDT_Float32);
            saveGrid("_topo_step.tif",ref.spacing.data(),GDT_Byte);
        }
        saveGrid("_solver_status.tif",ref.status.data(),GDT_Byte);
    }
    QJsonArray swaths;
    Products products;
    {
        std::vector<Cell> cells(size_t(g.w)*g.h);
        for(size_t k=0;k<scenes.size();++k) {
            const auto& s=scenes[k];
            QJsonArray offsets;for(auto y:s.y)offsets.append(y);
            swaths.append(QJsonObject{{"iw",s.sw},{"firstColumn",s.x},{"burstFirstRows",offsets}});
            accumulate(s,g,ref,cells,
                [&](int pct,QString what){progress(25+int((50*k+0.50*pct)/scenes.size()),what);});
        }
        auto stage=[&](QString name,bool flat){
            auto ds=create(dir+"/"+diag+name,g.w,g.h,GDT_Float32,nullptr);
            std::vector<float> row(g.w);
            for(int y=0;y<g.h;++y){
                for(int x=0;x<g.w;++x){
                    const auto& cell=cells[y*g.w+x];
                    row[x]=flat?cell.flatPhase:cell.rawPhase;
                }
                write(ds.get(),y,1,row.data(),GDT_Float32);
            }
            finish(ds);
        };
        stage("_raw_phase.tif",false);
        if(ref.enabled)stage("_flat_removed_phase.tif",true);
        {
            auto ds=create(dir+"/"+diag+"_owner.tif",g.w,g.h,GDT_Int32,nullptr);
            std::vector<int> ids(g.w);
            for(int y=0;y<g.h;++y){
                for(int x=0;x<g.w;++x)ids[x]=cells[y*g.w+x].owner;
                write(ds.get(),y,1,ids.data(),GDT_Int32);
            }
            finish(ds);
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
    raster(radar+"_corr.tif",products.concentration.data(),GDT_Float32);
    {
        std::vector<float> phase(products.ifg.size(),-9999.f);
        for(size_t i=0;i<phase.size();++i)
            if(products.ifg[i]!=Z{})phase[i]=std::arg(products.ifg[i]);
        raster(radar+"_phase.tif",phase.data(),GDT_Float32);
    }
    auto filtered=params.prefilter?sar::goldsteinFilter(products.ifg.data(),g.w,g.h,0.6,32,5,4096):products.ifg;
    check(filtered.size()==products.ifg.size(),"Goldstein filter failed");
    { std::vector<float> ph(filtered.size(),-9999.f);
      for(size_t i=0;i<ph.size();++i)if(products.ifg[i]!=Z{} && filtered[i]!=Z{})ph[i]=std::arg(filtered[i]);
      if(params.prefilter)raster(radar+"_filtered_phase.tif",ph.data(),GDT_Float32);
      std::vector<unsigned char> validNative(ph.size());
      for(size_t i=0;i<ph.size();++i)
          validNative[i]=products.ifg[i]!=Z{} && products.coh[i]>=0 && products.coh[i]<=1;
      raster(radar+"_validity.tif",validNative.data(),GDT_Byte); }
    MapStats stats;
    const int valid=geocode(g,map,products,filtered,dir+"/"+geo,params.enableVisualization,stats,
        [&](int pct,QString what){progress(80+pct/5,what);},ref);
    QStringList written{"_validity","_radar_index","_radar_offset","_coherence","_wrapped_phase","_corr"};
    if(ref.terrain)written<<"_topo_before_rad"<<"_topo_after_rad";
    if(params.enableVisualization)written<<"_color";
    for(const auto& suffix:written){
        auto ds=openRaster(dir+"/"+geo+suffix+".tif");
        spatial::inheritedGrid(ds.get(),map.gridReport);
    }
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
    band(geo+"_corr.tif","phase_concentration",show);
    band(geo+"_validity.tif","validity",false);
    band(geo+"_wrapped_phase.tif","phase",false);
    band(geo+"_coherence.tif","coherence",false);

    band(radar+"_coh.tif","coherence",false,false);
    band(radar+"_corr.tif","phase_concentration",false,false);
    QJsonObject record{{"filter","Goldstein"},{"filterAlpha",0.6},{"filterWindow",32},{"polarization",pol},{"swaths",swaths},{"rangeLooks",g.rx},{"azimuthLooks",g.ay},
        {"radarWidth",g.w},{"radarHeight",g.h},{"firstUtcUs",QString::number(g.epoch)},
        {"firstRangeM",g.r0},{"fullResRangeSpacingM",g.dr},{"fullResLineSec",g.dt},
        {"phaseReference",params.enableDifferential?"DEM":params.enableFlatEarth?"ellipsoid":"none"},
        {"terrainGeocoding",bool(map.terrain)},{"epsg",map.epsg},{"mapWidth",map.w},{"mapHeight",map.h},
        {"geotransform",QJsonArray{map.gt[0],map.gt[1],map.gt[2],map.gt[3],map.gt[4],map.gt[5]}},
        {"validMapPixels",valid},{"meanRadarCoherence",products.mean},{"validRadarCells",products.valid}};
    record["coordinateChain"]=QJsonObject{{"ecef","EPSG:4978 m"},{"geographic","WGS84 longitude,latitude degrees"},
        {"height","ellipsoidal m"},{"angles","radians in trigonometry"},{"gridSource",map.gridReport["policy"]},
        {"lookup","1-based row-major, 0 invalid"}};
    record["outputGrid"]=map.gridReport;
    record["verifiedGridCount"]=written.size();
    record["demPreflight"]=preflight;
    if(map.gridReport["policy"]=="utm")record["utmSelection"]=map.footprint.report(map.epsg);
    record["radarLookup"]=geo+"_radar_index.tif";
    if(!params.prefilter){record["filter"]="none";record.remove("filterAlpha");record.remove("filterWindow");}
    record["offsetScale"]=32768;record["radarOffset"]=geo+"_radar_offset.tif";
    record["version"]=INSAR_VERSION;
    record["referenceChecks"]=ref.audit();
    if(ref.terrain){
        record["adaptiveTopo"]=QJsonObject{{"before",geo+"_topo_before_rad.tif"},
            {"after",geo+"_topo_after_rad.tif"},{"testOffset",QJsonArray{11,3}},
            {"selectorOffset",QJsonArray{16,4}},{"limitsRad",QJsonArray{.03,.10,.30}},
            {"mapSampling","nearest multilook centre, absolute cell test error"}};
    }
    record["radarOwner"]=diag+"_owner.tif";
    if(out.metadata.baseline.valid){
        record["perpendicularM"]=out.metadata.baseline.perpendicular;
        record["baselineConvention"]=out.metadata.baseline.convention.isEmpty()
            ? QStringLiteral("legacy_unspecified") : out.metadata.baseline.convention;
    }
    record["masterOrbit"]=out.metadata.orbitMaster.source;
    record["slaveOrbit"]=out.metadata.orbitSlave.source;
    record["masterOrbitAudit"]=out.metadata.orbitMaster.audit;
    record["slaveOrbitAudit"]=out.metadata.orbitSlave.audit;
    record["masterEOF"]=out.metadata.orbitMaster.orbitFile;
    record["slaveEOF"]=out.metadata.orbitSlave.orbitFile;
    record["demPath"]=params.demPath;
    if(map.terrain)record["terrain"]=map.terrain->report();
    record["corrEstimator"]="sum_cross_over_sum_magnitudes_5x5";
    record["meanMapCorr"]=stats.corrSum/valid;
    record["meanMapCoherence"]=stats.cohSum/valid;
    record["solver"]=QJsonObject{{"dx",Reference::dx},{"dy",Reference::dy},
        {"flatOnly",double(ref.counts[FlatOnly])},{"direct",double(ref.counts[Direct])},
        {"bracketed",double(ref.counts[Bracketed])},{"demMissing",double(ref.counts[OutsideDem])},
        {"noIntersection",double(ref.counts[NoIntersection])},{"noRoot",double(ref.counts[NoRoot])}};
    record["rejections"]=QJsonObject{{"rawReferenceUnavailable",double(ref.skipped)},
        {"rawZeroOrInvalid",double(ref.zeroSamples)},{"radarNoObservation",g.w*g.h-products.accepted},
        {"radarWindow",products.accepted-products.valid},{"mapDemMissing",stats.demMissing},
        {"mapProjection",stats.projectionFailed},{"mapOutsideGrid",stats.offGrid},{"mapNoSupport",stats.noSupport}};
    if(show)out.metadata.quality.meanCoherence=products.mean;
    qDebug()<<"[S1-IFG]"<<record;
    return record;
}
}
