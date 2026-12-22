#include "services/interferogram/S1Output.h"
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include <QTemporaryDir>
#include <cassert>
using namespace s1ifg;
int main(int argc,char** argv){
    assert(argc==8);
    GDALAllRegister();
    Sums s;
    s.add(1,2,1);s.add(-2,-1,1);
    assert(std::abs(s.coherence()-0.8)<1e-8);
    s.add(0,1,1);assert(s.used==2);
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
    Grid g;g.init(scenes,20,4,second);
    Map map;map.init(scenes,80,{});
    qDebug()<<g.w<<g.h<<map.epsg<<map.w<<map.h;
    assert(map.epsg==32643);
    for(auto& a:scenes)qDebug()<<a.sw<<a.x<<a.y.front()<<a.y.back();
    Reference ref{g,map,true,false};
    ref.prepare(1000);assert(std::isfinite(ref.value(2000,1000)));
    State sat; double t=g.seconds(1000), rs=0;
    Vec point{};
    assert(g.master(t,sat) && ground(sat,g.range(2016),0,point));
    assert(g.slave.locate(point,t,rs));
    // Independent synthetic propagation phases at an exact reference knot.
    auto m=std::polar(1.,-2*tau*g.range(2016)/g.lambda);
    auto slave=std::polar(1.,-2*tau*rs/g.lambda);
    assert(std::abs(std::arg(m*std::conj(slave)*std::polar(1.,ref.value(2016,1000))))<1e-6);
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
    params.demPath="/vsimem/z.tif";params.enableDifferential=true;
    Map region;region.init(scenes,80,{});
    auto dem=create(params.demPath,region.w,region.h,GDT_Float32,&region);
    assert(dem->GetRasterBand(1)->Fill(2400)==CE_None);finish(dem);
    QTemporaryDir dir;assert(QDir(dir.path()).mkdir("radar") && QDir(dir.path()).mkdir("geocoded"));
    QsarProduct out;
    for(auto v:xml.orbitList)out.metadata.orbitSlave.stateVectors.append(
        OrbitStateVector{v.utcTime,0,v.posX,v.posY,v.posZ,v.velX,v.velY,v.velZ,v.subMsUs});
    auto result=process(scenes,"VV",dir.path(),out,params,[](int,QString){});
    assert(result["meanRadarCoherence"].toDouble()>.99999);
    auto d=openRaster(dir.path()+"/geocoded/S1_VV_wrapped_phase.tif");
    double lo,hi,avg,sd;
    assert(d->GetRasterBand(1)->ComputeStatistics(false,&lo,&hi,&avg,&sd,nullptr,nullptr)==CE_None);
    qDebug()<<"phase"<<lo<<hi<<avg<<sd;
    assert(std::abs(avg-tau/4)<1e-4 && sd<1e-4);
}
