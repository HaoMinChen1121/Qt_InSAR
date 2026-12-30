#pragma once
#include "RdPlan.h"
#include "RdFacet.h"
#include "RdRangeGrid.h"
#include "domain/Provenance.h"
#include <thread>
#include <QElapsedTimer>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <QCache>
#include <QRect>
#include <QPolygonF>
namespace grdrd {
struct GammaStats {
    qint64 count=0;
    double sum=0,mean=0,m2=0,lo=0,hi=0;
    void ingest(const std::vector<float>& data,const std::vector<GByte>& mask){
        for(size_t i=0;i<data.size();++i)if(mask[i]){
            double db=10*std::log10(double(data[i]));
            if(!count)lo=hi=db;
            lo=std::min(lo,db);hi=std::max(hi,db);
            double delta=db-mean;mean+=delta/(++count);m2+=delta*(db-mean);sum+=data[i];
        }
    }
    QJsonObject json()const{
        if(!count)return {{"count",0}};
        return {{"count",double(count)},{"meanLinear",sum/count},{"meanDb",mean},{"minDb",lo},{"maxDb",hi},{"stdDb",std::sqrt(m2/count)}};
    }
};
struct Warp {
    Request input;
    QString folder;
    int threads=2;
    bool dual=false,predict=true,rtc=false,globalRtc=false,mesh=false;
    bool bilinear=true,strict=false;
    int zone=0;   // EPSG, 0 selects all planned grids
    QRect window; // optional zero-based map pixel window on a single planned grid
};
struct Block {
    int x,y,w,h;
    std::vector<float> power;
    std::vector<GByte> mask;
};
inline void transfer(GDALRasterBand* b,int x,int y,int w,int h,void* p,GDALDataType type,bool write=false){
    require(b&&b->RasterIO(write?GF_Write:GF_Read,x,y,w,h,p,w,h,type,0,0)==CE_None,"地形校正栅格读写失败");
}
class Samples {
    grd::Dataset src{nullptr,GDALClose},mask{nullptr,GDALClose};
    GDALRasterBand *band=nullptr,*quality=nullptr;
    QCache<quint64,Block> cache{64};
    int w,h,hasNoData=0;
    double nodata=0;
    Block* last=nullptr;
    float value(int x,int y){
        if(x<0||x>=w||y<0||y>=h)return -9999;
        int a=x/256*256,b=y/256*256;
        if(!last||last->x!=a||last->y!=b){
            quint64 key=(quint64(a)<<32)|quint64(b);
            last=cache.object(key);
            if(!last){
                auto v=std::make_unique<Block>();
                v->x=a;v->y=b;v->w=std::min(256,w-a);v->h=std::min(256,h-b);
                v->power.resize(v->w*v->h);v->mask.resize(v->power.size());
                transfer(band,a,b,v->w,v->h,v->power.data(),GDT_Float32);
                transfer(quality,a,b,v->w,v->h,v->mask.data(),GDT_Byte);
                last=v.get();cache.insert(key,v.release());
            }
        }
        int i=(y-b)*last->w+x-a;
        float z=last->power[i];
        return last->mask[i]&&std::isfinite(z)&&z>0&&(!hasNoData||z!=nodata)?z:-9999;
    }
public:
    Samples(QString file,QString maskFile,int width,int height):w(width),h(height){
        src.reset((GDALDataset*)GDALOpen(file.toUtf8(),GA_ReadOnly));
        require(src&&src->GetRasterXSize()==w&&src->GetRasterYSize()==h,"功率波段不可用");
        band=src->GetRasterBand(1);nodata=band->GetNoDataValue(&hasNoData);
        if(!maskFile.isEmpty()){
            mask.reset((GDALDataset*)GDALOpen(maskFile.toUtf8(),GA_ReadOnly));
            require(mask&&mask->GetRasterXSize()==w&&mask->GetRasterYSize()==h,"掩膜不可用");
            quality=mask->GetRasterBand(1);
        }else quality=band->GetMaskBand();
        require(quality,"缺少有效掩膜");
    }
    Result sample(double x,double y,bool bilinear,float& out,const RangeGrid* grid=nullptr){
        if(!(x>=-.5&&x<w-.5&&y>=-.5&&y<h-.5))return Result::OutsideRadar;
        if(!bilinear){
            float z=value(int(x+.5),int(y+.5));
            if(z<=0)return Result::InvalidPower;
            out=z;return Result::Valid;
        }
        int a=int(std::floor(x)),b=int(std::floor(y));
        double u=x-a,v=y-b,total=0,used=0;
        for(int j=0;j<2;++j)for(int i=0;i<2;++i){
            double weight=(i?u:1-u)*(j?v:1-v);
            if(!weight)continue;
            double correction=1;
            if(grid){
                if(!grid->box.contains(a+i,b+j))continue;
                correction=grid->data[size_t(b+j-grid->box.top())*grid->box.width()+a+i-grid->box.left()];
                if(correction<=0)continue;
            }
            float z=value(a+i,b+j);
            if(z<=0)return Result::InvalidPower;
            total+=weight*z*correction;used+=weight;
        }
        if(!(used>0))return Result::InvalidPower;
        out=float(total/used);return Result::Valid;
    }
};
inline grd::Dataset output(QString file,int w,int h,double* gt,OGRSpatialReference& crs,bool mask){
    CPLStringList opts;
    for(auto s:{"TILED=YES","BLOCKXSIZE=256","BLOCKYSIZE=256","BIGTIFF=IF_SAFER","COMPRESS=DEFLATE"})opts.AddString(s);
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");require(driver,"缺少 GTiff");
    grd::Dataset ds(driver->Create(file.toUtf8(),w,h,1,mask?GDT_Byte:GDT_Float32,opts.List()),GDALClose);
    require(ds&&ds->SetSpatialRef(&crs)==CE_None&&ds->SetGeoTransform(gt)==CE_None&&
            ds->GetRasterBand(1)->SetNoDataValue(mask?0:-9999)==CE_None,"无法创建地形校正输出");
    return ds;
}
// Build an annotation perimeter solely for testing missing DEM coverage in strict mode.
inline QPolygonF perimeter(const Geometry& g){
    QPolygonF edges[4],result;
    for(auto p:g.points){
        QPointF xy(p.lon,p.lat);
        if(p.line==0)edges[0]<<xy;
        else if(p.line==g.height-1)edges[2]<<xy;
        else if(p.col==0)edges[3]<<xy;
        else if(p.col==g.width-1)edges[1]<<xy;
    }
    for(int k=0;k<4;++k){
        if(k>=2)std::reverse(edges[k].begin(),edges[k].end());
        result+=edges[k];
    }
    return result;
}
inline bool sameRadar(const Geometry& a,const Geometry& b){
    if(a.width!=b.width||a.height!=b.height||a.dt!=b.dt||a.epoch!=b.epoch||a.duration!=b.duration||
       a.spacing!=b.spacing||a.orbit.size()!=b.orbit.size()||a.conversions.size()!=b.conversions.size()||
       a.points.size()!=b.points.size())return false;
    for(size_t i=0;i<a.orbit.size();++i){
        auto& x=a.orbit[i];auto& y=b.orbit[i];
        if(x.t!=y.t||(x.state.pos-y.state.pos).norm()!=0||(x.state.vel-y.state.vel).norm()!=0)return false;
    }
    for(size_t i=0;i<a.conversions.size();++i){
        auto& x=a.conversions[i];auto& y=b.conversions[i];
        if(x.t!=y.t||x.gr0!=y.gr0||x.sr0!=y.sr0||x.grsr!=y.grsr||x.srgr!=y.srgr)return false;
    }
    for(size_t i=0;i<a.points.size();++i){
        auto& x=a.points[i];auto& y=b.points[i];
        if(x.line!=y.line||x.col!=y.col||x.lon!=y.lon||x.lat!=y.lat||x.height!=y.height)return false;
    }
    return true;
}
// Rolling azimuth LUT predicts a seed only. Every pixel still solves zero Doppler.
struct RowSeed {
    double previous=-1,slope=0;
    int row=-2;
    double guess(int j,double dt,double fallback)const{
        return row==j-1&&previous>=0&&std::abs(slope)<4*dt?previous+slope:fallback;
    }
    void update(int j,double t){
        slope=row==j-1?t-previous:0;previous=t;row=j;
    }
};
inline QString execute(const Warp& job,grd::Progress& progress){
    require(job.threads>=1&&job.threads<=8&&QDir(job.folder).exists()&&!job.folder.isEmpty(),"输出目录或线程数无效");
    require(!job.input.dem.isEmpty(),"请先设为处理地形");
    require(job.input.crop==QRect()||(!job.strict&&job.window==QRect()),"源裁剪不能与整景严格或目标窗口同时使用");
    QElapsedTimer time;time.start();
    Geometry g;
    auto report=plan(job.input,&g);
    require(!report["unitReviewRequired"].toBool()||job.input.confirmedUnits,"请核对 DEM 单位");
    report["unitConfirmed"]=job.input.confirmedUnits;
    auto planMs=time.elapsed();
    const bool trial=!report["geometryPassed"].toBool();
    require(!trial||(job.input.diagnosticCrop&&report["diagnosticEligible"].toBool()),"几何核查超限，禁止正式输出");
    report["diagnosticOnly"]=trial;
    auto status=report["demStatus"].toString();
    require(status!="blocked"&&status!="readError","处理地形不可用，请检查预检报告");
    require(!job.strict||status=="allSamplesValid","严格模式要求全部注释点高程有效");
    require(!progress.cancel,"已取消");
    auto product=backscatter::Product::read(job.input.manifest);
    QString maskPath;
    for(auto b:product.bands)if(b.path==job.input.bandPath){
        auto name=b.data["mask"].toString();
        if(!name.isEmpty())maskPath=QFileInfo(b.path).dir().filePath(name);
        report["layerType"]=b.data["layerType"];
    }
    if(job.rtc){
        require(!trial&&report["layerType"]=="betaNought Linear","实验 RTC 仅支持通过核查的线性 Beta⁰");
        report.insert("inputLayerType",report.value("layerType").toString());
        report["rtcMethod"]="map cell TIN projected area ratio; ambiguous returns excluded";
        report["experimental"]=true;
        report["rtcProfileRadiusM"]=3000;report["rtcProfileStepM"]=30;
        report["rtcAreaSubdivisionM"]=30;report["rtcProjectionFloor"]=0.05;
        report["rtcFlags"]="1 shadow, 2 layover, 4 incomplete DEM or projection coverage, 8 grazing, 255 not evaluated";
    }
    QString peerPath,peerMask,peerPol,peerXml;
    if(job.dual){
        require(!trial,"双极化需两个波段独立通过核查");
        peerPol=report["polarization"]=="VV"?"VH":"VV";
        require(report["polarization"]=="VV"||report["polarization"]=="VH","仅支持 VV/VH");
        for(auto b:product.bands)if(!b.mask&&b.pol==peerPol&&b.data["layerType"]==report["layerType"]){
            peerPath=b.path;
            auto name=b.data["mask"].toString();
            if(!name.isEmpty())peerMask=QFileInfo(b.path).dir().filePath(name);
        }
        require(!peerPath.isEmpty()&&peerPath!=job.input.bandPath,"同一 QSAR 缺少独立配对功率波段");
        Geometry other;
        auto req=job.input;req.bandPath=peerPath;
        auto second=plan(req,&other);
        require(second["geometryPassed"].toBool()&&sameRadar(g,other)&&second["grids"]==report["grids"],
                "双极化几何不一致或未通过核查，请单独执行");
        peerXml=second["annotation"].toString();
        report["peerPreflight"]=second;
    }
    planMs=time.elapsed();
    report["sharedGeometry"]=job.dual;
    report["azimuthSeedLut"]=job.predict;
    if(job.rtc)report["layerType"]="Gamma0 RTC TIN Linear";
    QTemporaryDir tmp(QDir(job.folder).absoluteFilePath(".rd-XXXXXX"));
    require(tmp.isValid(),"无法创建临时目录");
    require(!job.mesh||job.globalRtc,"二维积分需距离格网");
    if(job.rtc){
        report["rtcAlgorithm"]=job.mesh?"Mesh2D":job.globalRtc?"RangeGrid":"TIN";
        report["validationStatus"]="experimental";
    }
    RangeGrid rangeGrid;
    if(job.globalRtc){
        require(job.rtc,"全距离向扫描需启用 RTC");
        auto start=time.elapsed();
        int gaps=rangeGrid.build(g,job.input,job.threads,progress,job.mesh);
        report["rangeGridMs"]=double(time.elapsed()-start);report["profilesWithGaps"]=gaps;
        report["rangeGridBytes"]=double(rangeGrid.data.size()*sizeof(float));
        report["rtcMethod"]="experimental 30m range strips, unit azimuth, interpolated factor, available DEM only";
        if(job.mesh){
            report["meshDiagnostics"]=QJsonObject{
                {"missingHeightSamples",double(rangeGrid.missingNodes.load())},
                {"nonConvergentSamples",double(rangeGrid.failedNodes.load())},
                {"undercoveredRadarBins",double(rangeGrid.uncoveredBins.load())}};
            report["rtcMethod"]="2D terrain triangles clipped to radar cells, 30m x up to 3 lines";
            report["layerType"]="Gamma0 RTC Mesh2D Linear";
        }else report["layerType"]="Gamma0 RTC RangeGrid Linear";
        report["maskPolicy"]="nearest cell plus local facet; exclude flagged neighbours";
        report.remove("rtcProfileRadiusM");report["profileMarginM"]=3000;
        require(!job.strict||!gaps,"严格模式要求完整距离向高程");
    }
    QJsonArray outputs;
    auto outline=perimeter(g);
    auto tiles=report["grids"].toArray();
    require(job.zone||job.window==QRect(),"局部窗口需指定一个分带");
    int tileCount=job.zone?1:tiles.size(),done=0;
    qint64 total=0;
    for(auto item:tiles){
        auto tile=item.toObject();int code=tile["epsg"].toInt();
        if(job.zone&&job.zone!=code)continue;
        const auto zoneStart=time.nsecsElapsed();
        QRect full(0,0,tile["width"].toInt(),tile["height"].toInt());
        auto roi=job.window==QRect()?full:job.window;
        require(roi.isValid()&&full.contains(roi),"窗口超出规划分带");
        int w=roi.width(),h=roi.height();
        require(qint64(w)*h<=3000000000LL,"单区超过 30 亿像元，请增大间距或选择窗口");
        auto transform=tile["geoTransform"].toArray();
        double step=job.input.step;
        double gt[]={transform.at(0).toDouble()+roi.x()*step,step,0,transform.at(3).toDouble()-roi.y()*step,0,-step};
        double west=tile["west"].toDouble(),east=tile["east"].toDouble();
        double south=tile["south"].toDouble(),north=tile["north"].toDouble();
        OGRSpatialReference dst;
        require(dst.importFromEPSG(code)==OGRERR_NONE,"无法建立输出 CRS");
        QString base=QString(trial?"RD_TEST_":job.rtc?"RD_RTC_EXP_":"RD_")+report["polarization"].toString()+"_"+QString::number(code);
        QString power=base+".tif",valid=base+"_valid.tif";
        auto out=output(tmp.filePath(power),w,h,gt,dst,false);
        auto flags=output(tmp.filePath(valid),w,h,gt,dst,true);
        out->GetRasterBand(1)->SetDescription(report["layerType"].toString().toUtf8());
        QString otherBase=QString(job.rtc?"RD_RTC_EXP_":"RD_")+peerPol+"_"+QString::number(code);
        grd::Dataset out2(nullptr,GDALClose),flags2(nullptr,GDALClose);
        if(job.dual){
            out2=output(tmp.filePath(otherBase+".tif"),w,h,gt,dst,false);
            flags2=output(tmp.filePath(otherBase+"_valid.tif"),w,h,gt,dst,true);
            out2->GetRasterBand(1)->SetDescription(report["layerType"].toString().toUtf8());
        }
        grd::Dataset localAngle(nullptr,GDALClose),projAngle(nullptr,GDALClose),qa(nullptr,GDALClose);
        QString aux=QString("RTC_%1_").arg(code);
        std::array<qint64,16> histogram{};
        GammaStats gamma1,gamma2;
        qint64 activeLay=0,passiveLay=0;
        if(job.rtc){
            localAngle=output(tmp.filePath(aux+"lia.tif"),w,h,gt,dst,false);
            projAngle=output(tmp.filePath(aux+"plia.tif"),w,h,gt,dst,false);
            qa=output(tmp.filePath(aux+"quality.tif"),w,h,gt,dst,true);
            require(qa->GetRasterBand(1)->SetNoDataValue(255)==CE_None,"RTC 质量标记写入失败");
            qa->GetRasterBand(1)->SetDescription("1 shadow | 2 layover | 4 incomplete | 8 grazing");
            for(auto raster:{localAngle.get(),projAngle.get()}){
                raster->GetRasterBand(1)->SetUnitType("degree");
                raster->GetRasterBand(1)->SetDescription(raster==localAngle.get()?"Local incidence":"Projected local incidence");
            }
        }
        int nx=(w+255)/256,blocks=nx*((h+255)/256),written=0;
        using Counts=std::array<qint64,int(Result::Count)>;
        Counts counts{},counts2{};
        std::mutex lock;
        std::atomic<int> next{0};
        std::atomic<bool> failed{false};
        std::exception_ptr error;
        // Only the coordinator touches output datasets. Bound pending tile memory.
        struct Tile {
            int x,y,w,h;
            std::vector<float> data;
            std::vector<GByte> mask;
            Counts local;
            std::vector<float> data2;
            std::vector<GByte> mask2;
            Counts local2;
            std::vector<float> lia,plia;
            std::vector<GByte> quality;
            qint64 activeLay,passiveLay;
        };
        std::deque<Tile> pending;
        std::condition_variable changed;
        const int workers=std::min(job.threads,blocks);
        const size_t capacity=size_t(workers)*2;
        size_t peak=0;
        int active=workers;
        qint64 writeNs=0;
        struct PhaseStats {qint64 worker=0,queue=0,gns=0,rns=0,sns=0,gn=0,rn=0,sn=0;};
        std::vector<PhaseStats> phases(workers);
        auto worker=[&](PhaseStats& stats){
            QElapsedTimer tick;tick.start();
            try{
                OGRSpatialReference map,geo;
                require(map.importFromEPSG(code)==OGRERR_NONE&&geo.importFromEPSG(4326)==OGRERR_NONE,"投影初始化失败");
                geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                spatial::CoordinateService ll(map,geo);
                require(ll.ready(),ll.error());
                TerrainGrid terrain;
                require(terrain.open(job.input.dem,job.input.profile,&geo),"无法在工作线程打开地形或高程格网");
                Samples src(job.input.bandPath,maskPath,g.width,g.height);
                std::unique_ptr<Samples> peer;
                if(job.dual)peer=std::make_unique<Samples>(peerPath,peerMask,g.width,g.height);
                while(!failed&&!progress.cancel){
                    int k=next++;if(k>=blocks)break;
                    int x=k%nx*256,y=k/nx*256,bw=std::min(w-x,256),bh=std::min(h-y,256);
                    std::vector<float> data(bw*bh,-9999);
                    std::vector<GByte> mask(bw*bh,0);
                    Counts local{},local2{};
                    std::vector<float> data2(job.dual?bw*bh:0,-9999);
                    std::vector<GByte> mask2(data2.size(),0);
                    std::vector<float> lia(job.rtc?bw*bh:0,-9999),plia=lia;
                    std::vector<GByte> quality(lia.size(),255);
                    qint64 localActive=0,localPassive=0;
                    RowSeed lut[256];
                    RadarPoint p;
                    double factor=1;
                    auto readPower=[&](Samples& band,float& value){
                        auto r=band.sample(p.col,p.line,job.bilinear,value,job.globalRtc?&rangeGrid:nullptr);
                        if(job.rtc&&r==Result::Valid){
                            value=float(value*factor);
                            if(!(value>0&&std::isfinite(value))){value=-9999;return Result::InvalidPower;}
                        }
                        return r;
                    };
                    double xx[256],yy[256],seed=-1;
                    int ok[256];
                    bool batch=false;
                    bool sampled=false;
                    qint64 rtcNs=0;
                    auto compute=[&](int col,int line){
                        double lon,lat,height=0;
                        if(batch){
                            if(!ok[col-x])return Result::OutsideZone;
                            lon=xx[col-x];lat=yy[col-x];
                        }else{
                            auto pt=ll.convert({gt[0]+(col+.5)*step,gt[3]-(line+.5)*step});
                            if(pt.status==spatial::Failure::Outside)return Result::OutsideZone;
                            if(!pt.ok())throw std::runtime_error("地图像元逆投影失败");
                            lon=pt.point.x;lat=pt.point.y;
                        }
                        if(lon<west||lon>=east||lat<south||lat>north)return Result::OutsideZone;
                        if(!terrain.mapHeight(lon,lat,height)){
                            if(terrain.failed())throw std::runtime_error("DEM 或改正格网读取失败");
                            if(job.strict&&outline.containsPoint({lon,lat},Qt::OddEvenFill))
                                throw std::runtime_error("严格模式发现影像范围内缺失高程");
                            return Result::MissingHeight;
                        }

                        const auto groundPoint=ecef(lon,lat,height);
                        double startT=job.predict?lut[col-x].guess(line-y,g.dt,seed):seed;
                        auto result=inverse(g,groundPoint,p,startT);
                        if(result!=Result::Valid&&startT>=0)result=inverse(g,groundPoint,p);
                        seed=result==Result::Valid?p.t:-1;
                        if(job.predict&&seed>=0)lut[col-x].update(line-y,seed);
                        if(result==Result::Valid&&!inCrop(job.input.crop,p.col,p.line))return Result::OutsideCrop;
                        if(job.rtc&&result==Result::Valid){
                            if(p.col<-.5||p.line<-.5||p.col>=g.width-.5||p.line>=g.height-.5)return Result::OutsideRadar;
                            const auto beforeRtc=sampled?tick.nsecsElapsed():0;
                            auto r=rtcPixel(terrain,lon,lat,groundPoint,g.state(p.t),step,!job.globalRtc);
                            bool reversed=r.localReverse;
                            if(job.globalRtc)rangeGrid.apply(p,r,false);
                            if(reversed)++localActive;
                            else if((r.flags&Layover)&&!(r.flags&Incomplete))++localPassive;
                            require(!terrain.failed(),"RTC 地形读取失败");
                            if(sampled){rtcNs=tick.nsecsElapsed()-beforeRtc;stats.rns+=rtcNs;++stats.rn;}
                            int n=(line-y)*bw+col-x;
                            lia[n]=r.local;plia[n]=r.projected;quality[n]=GByte(r.flags);
                            if(job.strict&&(r.flags&Incomplete))throw std::runtime_error("严格模式下 RTC 剖面高程缺失");
                            if(r.flags)return Result::InvalidFacet;
                            factor=job.globalRtc&&job.bilinear?1.:r.factor;
                        }
                        return result;
                    };
                    for(int j=0;j<bh;++j){
                        if(progress.cancel||failed)return;
                        seed=-1;
                        for(int i=0;i<bw;++i){xx[i]=gt[0]+(x+i+.5)*step;yy[i]=gt[3]-(y+j+.5)*step;}
                        batch=ll.geographicRow(xx,yy,bw,ok);
                        for(int i=0;i<bw;++i){
                            int n=j*bw+i;
                            sampled=((n+37u*x+13u*y)%257u)==0;
                            rtcNs=0;
                            auto beginNs=sampled?tick.nsecsElapsed():0;
                            auto result=compute(x+i,y+j);
                            const bool timeSource=sampled&&result==Result::Valid;
                            if(sampled){
                                auto end=tick.nsecsElapsed();
                                stats.gns+=end-beginNs-rtcNs;++stats.gn;beginNs=end;
                            }
                            if(peer){
                                auto r=result==Result::Valid?readPower(*peer,data2[n]):result;
                                ++local2[int(r)];mask2[n]=r==Result::Valid;
                            }
                            if(result==Result::Valid)result=readPower(src,data[n]);
                            if(timeSource){stats.sns+=tick.nsecsElapsed()-beginNs;++stats.sn;}
                            ++local[int(result)];mask[n]=result==Result::Valid;
                        }
                    }
                    auto queueBegin=tick.nsecsElapsed();
                    std::unique_lock<std::mutex> guard(lock);
                    changed.wait(guard,[&]{return failed||progress.cancel||pending.size()<capacity;});
                    stats.queue+=tick.nsecsElapsed()-queueBegin;
                    if(failed||progress.cancel)return;
                    pending.push_back({x,y,bw,bh,std::move(data),std::move(mask),local,std::move(data2),std::move(mask2),local2,std::move(lia),std::move(plia),std::move(quality),localActive,localPassive});
                    peak=std::max(peak,pending.size());
                    guard.unlock();
                    changed.notify_all();
                }
            }catch(...){
                std::lock_guard<std::mutex> guard(lock);
                failed=true;
                if(!error)error=std::current_exception();
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(workers);
        try{
            for(int i=0;i<workers;++i)pool.emplace_back([&,i]{
                QElapsedTimer work;work.start();
                worker(phases[i]);
                phases[i].worker=work.nsecsElapsed();
                std::lock_guard<std::mutex> guard(lock);
                --active;
                changed.notify_all();
            });
            while(written<blocks){
                std::unique_lock<std::mutex> guard(lock);
                changed.wait(guard,[&]{return failed||progress.cancel||!pending.empty()||!active;});
                if(failed||progress.cancel||pending.empty())break;
                auto tile=std::move(pending.front());
                pending.pop_front();
                guard.unlock();
                changed.notify_all();
                if(job.rtc){
                    gamma1.ingest(tile.data,tile.mask);
                    if(job.dual)gamma2.ingest(tile.data2,tile.mask2);
                    activeLay+=tile.activeLay;passiveLay+=tile.passiveLay;
                }
                auto start=time.nsecsElapsed();
                transfer(out->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.data.data(),GDT_Float32,true);
                transfer(flags->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.mask.data(),GDT_Byte,true);
                if(job.dual){
                    transfer(out2->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.data2.data(),GDT_Float32,true);
                    transfer(flags2->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.mask2.data(),GDT_Byte,true);
                    for(size_t i=0;i<counts2.size();++i)counts2[i]+=tile.local2[i];
                }
                if(job.rtc){
                    transfer(localAngle->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.lia.data(),GDT_Float32,true);
                    transfer(projAngle->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.plia.data(),GDT_Float32,true);
                    transfer(qa->GetRasterBand(1),tile.x,tile.y,tile.w,tile.h,tile.quality.data(),GDT_Byte,true);
                    for(auto f:tile.quality)if(f<16)++histogram[f];
                }
                writeNs+=time.nsecsElapsed()-start;
                for(size_t i=0;i<counts.size();++i)counts[i]+=tile.local[i];
                progress.percent=(job.globalRtc?30:0)+int((job.globalRtc?69.:99.)*(done+double(++written)/blocks)/tileCount);
            }
        }catch(...){
            std::lock_guard<std::mutex> guard(lock);
            failed=true;
            if(!error)error=std::current_exception();
        }
        {
            std::lock_guard<std::mutex> guard(lock);
            if(written!=blocks)failed=true;
        }
        changed.notify_all();
        for(auto& t:pool)t.join();
        if(error)std::rethrow_exception(error);
        require(!progress.cancel&&written==blocks,"已取消或分块未完成");
        auto flushStart=time.nsecsElapsed();
        CPLErrorReset();out.reset();flags.reset();out2.reset();flags2.reset();localAngle.reset();projAngle.reset();qa.reset();
        writeNs+=time.nsecsElapsed()-flushStart;
        require(CPLGetLastErrorType()<CE_Failure,"输出文件刷新失败");
        QJsonObject quality;int i=0;
        for(auto key:{"valid","outsideZoneOrEnvelope","missingHeight","outsideRadar","nonConvergent","invalidSource","outsideCrop","invalidFacet"})
            quality[key]=double(counts[i++]);
        PhaseStats sum;
        for(const auto& t:phases){
            sum.worker+=t.worker;sum.queue+=t.queue;
            sum.gns+=t.gns;sum.rns+=t.rns;sum.sns+=t.sns;
            sum.gn+=t.gn;sum.rn+=t.rn;sum.sn+=t.sn;
        }
        // Zone totals shared across polarizations. Worker time includes queue wait.
        QJsonObject timings{{"workerMs",sum.worker/1e6},{"queueWaitMs",sum.queue/1e6},
            {"writeAndFlushMs",writeNs/1e6},{"wallMs",(time.nsecsElapsed()-zoneStart)/1e6},
            {"geometrySamples",double(sum.gn)},{"rtcSamples",double(sum.rn)},{"sourceSamples",double(sum.sn)}};
        if(sum.gn)timings["sampledGeometryUs"]=sum.gns/1e3/sum.gn;
        if(sum.rn)timings["sampledRtcUs"]=sum.rns/1e3/sum.rn;
        if(sum.sn)timings["sampledSourceUs"]=sum.sns/1e3/sum.sn;
        auto coverage=[&](const QJsonObject& q){
            double v=q["valid"].toDouble(), src=v+q["invalidSource"].toDouble(), ev=src+q["invalidFacet"].toDouble();
            QJsonObject c{{"evaluated",ev},{"rectanglePercent",100*v/(double(w)*h)}};
            if(src)c["sourceValidPercent"]=100*v/src;
            if(job.rtc&&ev)c["rtcValidPercent"]=100*v/ev;
            return c;
        };
        total+=counts[0];
        outputs.append(QJsonObject{{"polarization",report.value("polarization")},{"annotation",report.value("annotation")},{"band",job.input.bandPath},{"epsg",code},{"file",power},{"mask",valid},{"width",w},{"height",h},
            {"geoTransform",QJsonArray{gt[0],step,0,gt[3],0,-step}},{"counts",quality},{"coverage",coverage(quality)},{"timings",timings},
            {"writeAndFlushMs",writeNs/1e6},{"tilesWritten",written},{"queuePeak",int(peak)},{"queueLimit",int(capacity)}});
        if(job.rtc){
            auto entry=outputs.last().toObject();
            QJsonObject rtc;QJsonArray hist;
            for(auto v:histogram)hist.append(double(v));
            rtc["histogram"]=hist;
            int bit=1;
            for(auto name:{"shadow","layover","incomplete","grazing"}){
                double sum=0;
                for(int k=1;k<16;++k)if(k&bit)sum+=histogram[k];
                rtc[name]=sum;bit*=2;
            }
            entry["rtcQuality"]=rtc;
            entry["gammaStats"]=gamma1.json();
            entry["layoverStats"]=QJsonObject{{"active",double(activeLay)},{"passive",double(passiveLay)},{"unclassified",rtc["layover"].toDouble()-activeLay-passiveLay}};
            entry["localIncidenceDeg"]=aux+"lia.tif";
            entry["projectedIncidenceDeg"]=aux+"plia.tif";
            entry["rtcMask"]=aux+"quality.tif";
            outputs.replace(outputs.size()-1,entry);
        }
        if(job.dual){
            auto second=outputs.last().toObject();
            second["file"]=otherBase+".tif";second["mask"]=otherBase+"_valid.tif";
            second["polarization"]=peerPol;second["annotation"]=peerXml;second["band"]=peerPath;
            i=0;
            for(auto key:{"valid","outsideZoneOrEnvelope","missingHeight","outsideRadar","nonConvergent","invalidSource","outsideCrop","invalidFacet"})
                quality[key]=double(counts2[i++]);
            if(job.rtc)second["gammaStats"]=gamma2.json();
            second["counts"]=quality;second["coverage"]=coverage(quality);
            outputs.append(second);
        }
        ++done;
    }
    require(done>0&&total>0,"所选区域无有效输出，请检查分带、DEM 及源掩膜");
    if(job.dual){
        double validPeer=0;
        for(auto v:outputs)if(v.toObject()["polarization"]==peerPol)validPeer+=v.toObject()["counts"].toObject()["valid"].toDouble();
        require(validPeer>0,"配对极化无有效输出");
    }
    report["elapsedThroughRasterMs"]=double(time.elapsed());
    report["preflightMs"]=double(planMs);
    report["rasterMs"]=double(time.elapsed()-planMs);
    report["outputs"]=outputs;report["stage"]="geometricTerrainCorrection";report["terrainCorrected"]=true;
    report["resampling"]=job.bilinear?"bilinear":"nearest";report["strict"]=job.strict;
    report["threads"]=job.threads;report["unit"]="linear power";report["radiometricFlattening"]=job.rtc;
    grd::save(tmp.filePath("rd_quality.json"),report);
    QJsonArray bands;
    for(auto value:outputs){
        auto b=value.toObject();
        if(!b.contains("polarization"))b["polarization"]=report.value("polarization");
        b["layerType"]=report.value("layerType");
        b["defaultVisible"]=true;
        b["unit"]="linear power";
        bands.append(b);
    }
    if(job.rtc){
        QSet<QString> seen;
        for(auto item:outputs){
            auto src=item.toObject();
            for(auto key:{"localIncidenceDeg","projectedIncidenceDeg","rtcMask"}){
                QString file=src[key].toString();
                if(seen.contains(file))continue;
                seen.insert(file);
                bool mask=QString(key)=="rtcMask";
                QJsonObject aux{{"file",file},{"layerType",QString::fromLatin1(key)},{"rtcAux",true},
                                {"unit",mask?"bitmask":"degree"},{"defaultVisible",false}};
                for(auto k:{"epsg","width","height","geoTransform","rtcQuality"})aux[k]=src.value(k);
                bands.append(aux);
            }
        }
    }
    auto manifest=report;
    manifest.remove("outputs");
    manifest["bands"]=bands;
    manifest["format"]="QSAR-1.0";
    manifest["schemaVersion"]="2.0";
    manifest["report"]="rd_quality.json";
    manifest["radar"]=false;
    manifest["sourceProduct"]=job.input.source;
    manifest["sourceMaster"]=QFileInfo(job.input.source).fileName();
    provenance::stamp(QDir(tmp.path()),manifest,"GRDTerrainCorrected",job.input.manifest,false);
    grd::save(tmp.filePath("terrain_corrected.qsar"),manifest);
    auto dest=QDir(job.folder).absoluteFilePath(QString(trial?"GRD_RD_TEST_":job.rtc?"GRD_RD_RTC_EXP_":"GRD_RD_")+QUuid::createUuid().toString(QUuid::WithoutBraces));
    require(!progress.cancel,"已取消");
    require(QDir().rename(tmp.path(),dest),"无法提交地形校正目录");
    tmp.setAutoRemove(false);progress.percent=100;return dest;
}
}
