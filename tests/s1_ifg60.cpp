#include "algorithms/RadarGeocode.h"
#include "services/interferogram/S1Output.h"
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include <QTemporaryDir>
#include <cassert>
#include "algorithms/TerrainGrid.h"
#include "algorithms/UnwrapRaster.h"
#include "dataaccess/impl/QsarIO.h"
#include "dataaccess/annotation/PreciseOrbit.h"
using namespace s1ifg;
int main(int argc,char** argv){
    assert(argc==8);
    GDALAllRegister();
    Sums s;
    s.add(1,2,1);s.add(-2,-1,1);
    assert(std::abs(s.coherence()-0.8)<1e-8);
    s.add(0,1,1);assert(s.used==2);
    Grid testGrid;testGrid.w=testGrid.h=5;
    Cell cell;cell.used=2;cell.cross=Z(s.cross);cell.p=s.p;cell.q=s.q;
    Products testProducts;testProducts.compute(testGrid,std::vector<Cell>(25,cell));
    assert(std::abs(testProducts.coh[12]-.8)<1e-6 && testProducts.concentration[12]==1);
    Sums ph;ph.add({0,1},1,{0,-1});assert(ph.cross==D(1,0));
    Grid tiny;tiny.w=tiny.h=2;
    Products prod;prod.coh={0,1,1,1};prod.concentration=prod.coh;
    std::vector<Z> f={{-1,.01f},{-1,-.01f},{-1,.01f},{-1,-.01f}};
    assert(std::abs(interpolate(tiny,prod,f,.5,.5).phase)>3.14);
    prod.coh[3]=-9999;assert(interpolate(tiny,prod,f,.5,.5).coherence==-9999);
    std::vector<Scene> scenes;
    QsarOrbitMeta second;
    for(int i=1;i<=6;++i){
        SlcAnnotationReader reader;
        assert(reader.open(QString::fromLocal8Bit(argv[i])));
        auto a=reader.readAll();
        if(i%2)scenes.push_back({a,"","","IW"+QString::number((i+1)/2)});
        if(i==2)for(auto v:a.orbitList)
            second.stateVectors.append(OrbitStateVector{v.utcTime,0,v.posX,v.posY,v.posZ,v.velX,v.velY,v.velZ,v.subMsUs});
    }
    double z=0;
    auto slope=[](double h,double& v){v=4200-1.1*h;return Direct;};
    assert(solveHeight(slope,0,z)==Bracketed && std::abs(z-2000)<0.5);
    assert(solveHeight([](double,double&){return OutsideDem;},0,z)==OutsideDem);
    if(qEnvironmentVariableIsSet("INSAR_POEORB_DIR")){
        const auto& id=scenes[0].xml.identity;
        auto pm=poe::find(".",id.missionId,id.startTime);
        auto ps=poe::find(".",id.missionId,id.startTime.addDays(12));
        qDebug()<<"POEORB"<<pm.file<<ps.file;
        assert(pm.vectors.size()>=18 && ps.vectors.size()>=18 && pm.file!=ps.file);
        bool caught=false;
        try{poe::find(".",id.missionId,id.startTime.addDays(1));}catch(std::exception&){caught=true;}
        assert(caught);
        Grid precise;auto copy=scenes;QsarOrbitMeta masterArc,slaveArc;
        masterArc.source=slaveArc.source="precise";
        masterArc.stateVectors=pm.vectors.toVector();slaveArc.stateVectors=ps.vectors.toVector();
        QTemporaryDir tmp;QsarProduct product;
        masterArc.orbitFile=pm.file;slaveArc.orbitFile=ps.file;
        product.metadata.orbitMaster=masterArc;product.metadata.orbitSlave=slaveArc;
        assert(QsarIO::write(tmp.path()+"/reg.qsar",product));
        auto read=QsarIO::read(tmp.path()+"/reg.qsar");
        assert(read.metadata.orbitSlave.orbitFile==ps.file && read.metadata.orbitMaster.orbitFile==pm.file);
        assert(read.metadata.orbitMaster.stateVectors.first().utcTime==pm.vectors.first().utcTime);
        precise.init(copy,20,4,read.metadata.orbitSlave,read.metadata.orbitMaster);
        State sat;assert(precise.master(12,sat));
        double plane=0,relief=0,seed=0;Map placeholder;
        Reference ref{precise,placeholder,true,false};
        assert(ref.knot(sat,12,870000,plane,relief,seed)==FlatOnly && std::isfinite(plane) && relief==0);
    }
    Grid g;g.init(scenes,20,4,second);
    Map map;map.init(scenes,80,{});
    qDebug()<<g.w<<g.h<<map.epsg<<map.w<<map.h;
    assert(map.epsg==32643);
    // Synthetic UTM heights on the actual Sentinel-1 footprint.
    auto utm=create("/vsimem/utm.tif",map.w,map.h,GDT_Float32,&map);
    assert(utm->GetRasterBand(1)->Fill(2400)==CE_None);finish(utm);
    TerrainProfile profile;profile.datum="ellipsoid";TerrainGrid heights;assert(heights.open("/vsimem/utm.tif",profile));
    int hits=0;
    for(auto& a:scenes)for(int row:a.y)for(int j=0;j<3;++j)for(int i=0;i<6;++i){
        State sv;Vec point{};
        assert(g.master(g.seconds(row+(j+.5)*a.xml.linesPerBurst/3),sv));
        double range=g.range(a.x+(i+.5)*a.xml.samplesPerBurst/6),z=0;
        auto status=solveHeight([&](double trial,double& sample){
            if(!ground(sv,range,trial,point))return NoIntersection;
            return heights.sample(point.x,point.y,point.z,sample)?Direct:OutsideDem;
        },0,z);
        if(status==Direct || status==Bracketed){assert(std::abs(z-2400)<.5);++hits;}
    }
    qDebug()<<"UTM synthetic DEM hits"<<hits;
    assert(hits==486);
    for(auto& a:scenes)qDebug()<<a.sw<<a.x<<a.y.front()<<a.y.back();
    Reference ref{g,map,true,false};
    double simulated=0,relief=0,seed=0;
    State sat; double t=g.seconds(1000), rs=0;
    Vec point{};
    assert(g.master(t,sat) && ground(sat,g.range(2016),0,point));
    assert(g.slave.locate(point,t,rs));
    // Independent synthetic propagation phases at an exact reference knot.
    auto m=std::polar(1.,-2*tau*g.range(2016)/g.lambda);
    auto slave=std::polar(1.,-2*tau*rs/g.lambda);
    assert(ref.knot(sat,g.seconds(1000),g.range(2016),simulated,relief,seed)==FlatOnly);
    assert(std::abs(std::arg(m*std::conj(slave)*std::polar(1.,-simulated)))<1e-6);
    auto asf=openRaster(argv[7]);double gt[6];assert(asf->GetGeoTransform(gt)==CE_None);
    int both=0,either=0;
    std::vector<float> row(asf->GetRasterXSize());
    for(int j=0;j<asf->GetRasterYSize();j+=10){
        assert(asf->GetRasterBand(1)->RasterIO(GF_Read,0,j,row.size(),1,row.data(),row.size(),1,GDT_Float32,0,0)==CE_None);
        for(int i=0;i<int(row.size());i+=10){
            double x=gt[0]+(i+.5)*gt[1],y=gt[3]+(j+.5)*gt[5],z=2400,t=12,r=0;
            assert(map.toEarth.ptr->Transform(1,&x,&y,&z));
            bool hit=false;
            if(g.master.locate({x,y,z},t,r))for(auto& a:scenes){
                int col=qRound((r-g.r0)/g.dr)-a.x;
                for(int b=0;b<int(a.y.size());++b){
                    int l=qRound(t/g.dt)-a.y[b];auto& burst=a.xml.burstList[b];
                    if(l>=0 && l<a.xml.linesPerBurst && burst.firstValidSample[l]>=0 &&
                        col>=burst.firstValidSample[l] && col<=burst.lastValidSample[l])hit=true;
                }
            }
            both+=hit && row[i]!=0;either+=hit || row[i]!=0;
        }
    }
    qDebug()<<"mask IoU"<<both<<either<<double(both)/either;
    assert(both>0.94*either);
    scenes.resize(1);auto& a=scenes.front();auto& xml=a.xml;
    xml.burstList.resize(2);xml.samplesPerBurst=400;
    for(auto& b:xml.burstList){b.firstValidSample.fill(0,xml.linesPerBurst);b.lastValidSample.fill(399,xml.linesPerBurst);}
    a.y.clear();a.master="/vsimem/m.tif";a.slave="/vsimem/s.tif";
    for(auto name:{a.master,a.slave}){
        auto ds=create(name,400,2*xml.linesPerBurst,GDT_CFloat32,nullptr);
        assert(ds->GetRasterBand(1)->Fill(name==a.master?0:1,name==a.master?1:0)==CE_None);
        finish(ds);
    }
    InterferogramParams params;
    params.terrainProfile=profile;
    params.demPath="/vsimem/z.tif";params.enableDifferential=true;
    Map region;region.init(scenes,80,{});
    auto dem=create(params.demPath,region.w,region.h,GDT_Float32,&region);
    assert(dem->GetRasterBand(1)->Fill(2400)==CE_None);finish(dem);
    QTemporaryDir dir;assert(QDir(dir.path()).mkdir("radar") && QDir(dir.path()).mkdir("geocoded"));
    QsarProduct out;
    for(auto v:xml.orbitList)out.metadata.orbitSlave.stateVectors.append(
        OrbitStateVector{v.utcTime,0,v.posX,v.posY,v.posZ,v.velX,v.velY,v.velZ,v.subMsUs});
    auto result=process(scenes,"VV",dir.path(),out,params,[](int,QString){});
    const auto audit=result["referenceChecks"].toObject();
    for(auto key:{"flatBisection","topoBisection","flatInterpolation","topoInterpolation","flatRotation","topoRotation"}){
        assert(audit[key].toObject()["samples"].toInt()>0);
        assert(audit[key].toObject()["maxAbsRad"].toDouble()<1e-4);
    }
    assert(audit["adaptiveAfter"].toObject()["samples"].toInt()>0);
    {
        Reference a{g,map,true,true};
        a.w=5;a.h=2;a.flat.resize(10);a.topo.resize(10);
        auto wave=[](int x,int y){
            const double amplitude[]={.01,.06,.2,.9};
            return (x%32==0)?0.:amplitude[x/32]*std::sin((x%32)*tau/64)*std::sin(y*tau/16);
        };
        a.refine([](int,QString){},wave);
        assert(a.refined==3 && a.dense==1 && a.spacing[1]==8 && a.spacing[2]==4);
        assert(a.controlBefore.peak>.4 && a.controlAfter.peak<.03);
        for(int y=0;y<8;++y)for(int x=96;x<128;++x)
            assert(a.sample(a.topo,x,y)==wave(x,y) && a.segment(x,y)==1);
    }
    auto owners=openRaster(dir.path()+"/"+result["radarOwner"].toString());
    assert(owners);
    double ownMin=0,ownMax=0;
    assert(owners->GetRasterBand(1)->ComputeStatistics(false,&ownMin,&ownMax,nullptr,nullptr,nullptr,nullptr)==CE_None);
    assert(ownMin==101 && ownMax==102);
    assert(result["meanRadarCoherence"].toDouble()>.99999);
    assert(result["meanMapCorr"].toDouble()>.9999 && result["meanMapCoherence"].toDouble()>.9999);
    auto reasons=result["rejections"].toObject();
    int total=result["validMapPixels"].toInt();
    for(auto key:reasons.keys())if(key.startsWith("map"))total+=reasons[key].toInt();
    assert(total==result["mapWidth"].toInt()*result["mapHeight"].toInt());
    for(auto file:{"geocoded/S1_VV_topo_after_rad.tif","geocoded/S1_VV_topo_before_rad.tif","geocoded/S1_VV_corr.tif","geocoded/S1_VV_coherence.tif","diagnostics/S1_VV_raw_phase.tif",
        "diagnostics/S1_VV_flat_removed_phase.tif","diagnostics/S1_VV_solver_status.tif",
        "diagnostics/S1_VV_simulated_flat_phase.tif","diagnostics/S1_VV_simulated_topo_phase.tif"})
        assert(openRaster(dir.path()+"/"+file));
    assert(out.bands.first().cohFile=="radar/S1_VV_coh.tif");
    UnwrappingParams u;u.mapGrid=false;u.polarization="VV";u.outputDir=dir.path();
    auto base=dir.path()+"/radar/S1_VV_";
    u.phasePath=base+"phase.tif";u.coherencePath=base+"coh.tif";u.concentrationPath=base+"corr.tif";
    u.radarLookup=dir.path()+"/geocoded/S1_VV_radar_index.tif";
    auto radarFile=unwrap::run(u,[](int){});
    auto unwrapped=openRaster(radarFile);
    auto manifest=radarGeo::run(radarFile,[](int){});
    auto mapped=openRaster(QFileInfo(manifest).dir().filePath("S1_VV_unw_phase_geo.tif"));
    assert(mapped->GetSpatialRef() && mapped->GetSpatialRef()->IsSame(&region.crs));
    assert(mapped->GetRasterXSize()==region.w);
    assert(!unwrapped->GetSpatialRef());
    u.concentrationPath=dir.path()+"/geocoded/S1_VV_corr.tif";
    bool rejected=false;
    try{unwrap::run(u,[](int){});}catch(const std::runtime_error&){rejected=true;}
    assert(rejected);
    auto mask=openRaster(dir.path()+"/geocoded/S1_VV_validity.tif");
    assert(mask->GetRasterBand(1)->GetRasterDataType()==GDT_Byte);
    auto d=openRaster(dir.path()+"/geocoded/S1_VV_wrapped_phase.tif");
    double lo,hi,avg,sd;
    assert(d->GetRasterBand(1)->ComputeStatistics(false,&lo,&hi,&avg,&sd,nullptr,nullptr)==CE_None);
    qDebug()<<"phase"<<lo<<hi<<avg<<sd;
    assert(std::abs(avg-tau/4)<1e-4 && sd<1e-4);
}
