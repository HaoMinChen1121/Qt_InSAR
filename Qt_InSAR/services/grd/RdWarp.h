#pragma once
#include "RdPlan.h"
#include "domain/Provenance.h"
#include <thread>
#include <QElapsedTimer>
#include <mutex>
#include <QCache>
#include <QRect>
#include <QPolygonF>
namespace grdrd {
struct Warp {
    Request input;
    QString folder;
    int threads=2;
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
    Result sample(double x,double y,bool bilinear,float& out){
        if(!(x>=-.5&&x<w-.5&&y>=-.5&&y<h-.5))return Result::OutsideRadar;
        if(!bilinear){
            float z=value(int(x+.5),int(y+.5));
            if(z<=0)return Result::InvalidPower;
            out=z;return Result::Valid;
        }
        int a=int(std::floor(x)),b=int(std::floor(y));
        double u=x-a,v=y-b,total=0;
        for(int j=0;j<2;++j)for(int i=0;i<2;++i){
            double weight=(i?u:1-u)*(j?v:1-v);
            if(!weight)continue;
            float z=value(a+i,b+j);
            if(z<=0)return Result::InvalidPower;
            total+=weight*z;
        }
        out=float(total);return Result::Valid;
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
    QTemporaryDir tmp(QDir(job.folder).absoluteFilePath(".rd-XXXXXX"));
    require(tmp.isValid(),"无法创建临时目录");
    QJsonArray outputs;
    auto outline=perimeter(g);
    auto tiles=report["grids"].toArray();
    require(job.zone||job.window==QRect(),"局部窗口需指定一个分带");
    int tileCount=job.zone?1:tiles.size(),done=0;
    qint64 total=0;
    for(auto item:tiles){
        auto tile=item.toObject();int code=tile["epsg"].toInt();
        if(job.zone&&job.zone!=code)continue;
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
        QString base=QString(trial?"RD_TEST_":"RD_")+report["polarization"].toString()+"_"+QString::number(code);
        QString power=base+".tif",valid=base+"_valid.tif";
        auto out=output(tmp.filePath(power),w,h,gt,dst,false);
        auto flags=output(tmp.filePath(valid),w,h,gt,dst,true);
        out->GetRasterBand(1)->SetDescription(report["layerType"].toString().toUtf8());
        int nx=(w+255)/256,blocks=nx*((h+255)/256),written=0;
        using Counts=std::array<qint64,int(Result::Count)>;
        Counts counts{};
        std::mutex lock;
        std::atomic<int> next{0};
        std::atomic<bool> failed{false};
        std::exception_ptr error;
        auto worker=[&]{
            try{
                OGRSpatialReference map,geo;
                require(map.importFromEPSG(code)==OGRERR_NONE&&geo.importFromEPSG(4326)==OGRERR_NONE,"投影初始化失败");
                geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
                spatial::CoordinateService ll(map,geo);
                require(ll.ready(),ll.error());
                TerrainGrid terrain;
                require(terrain.open(job.input.dem,job.input.profile,&geo),"无法在工作线程打开地形或高程格网");
                Samples src(job.input.bandPath,maskPath,g.width,g.height);
                while(!failed&&!progress.cancel){
                    int k=next++;if(k>=blocks)break;
                    int x=k%nx*256,y=k/nx*256,bw=std::min(w-x,256),bh=std::min(h-y,256);
                    std::vector<float> data(bw*bh,-9999);
                    std::vector<GByte> mask(bw*bh,0);
                    Counts local{};
                    double xx[256],yy[256],seed=-1;
                    int ok[256];
                    bool batch=false;
                    auto compute=[&](int col,int line,float& z){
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
                        RadarPoint p;
                        const auto groundPoint=ecef(lon,lat,height);
                        auto result=inverse(g,groundPoint,p,seed);
                        if(result!=Result::Valid&&seed>=0)result=inverse(g,groundPoint,p);
                        seed=result==Result::Valid?p.t:-1;
                        if(result==Result::Valid&&!inCrop(job.input.crop,p.col,p.line))return Result::OutsideCrop;
                        return result==Result::Valid?src.sample(p.col,p.line,job.bilinear,z):result;
                    };
                    for(int j=0;j<bh;++j){
                        if(progress.cancel||failed)return;
                        seed=-1;
                        for(int i=0;i<bw;++i){xx[i]=gt[0]+(x+i+.5)*step;yy[i]=gt[3]-(y+j+.5)*step;}
                        batch=ll.geographicRow(xx,yy,bw,ok);
                        for(int i=0;i<bw;++i){
                            int n=j*bw+i;
                            auto result=compute(x+i,y+j,data[n]);
                            ++local[int(result)];mask[n]=result==Result::Valid;
                        }
                    }
                    std::lock_guard<std::mutex> guard(lock);
                    transfer(out->GetRasterBand(1),x,y,bw,bh,data.data(),GDT_Float32,true);
                    transfer(flags->GetRasterBand(1),x,y,bw,bh,mask.data(),GDT_Byte,true);
                    for(size_t i=0;i<counts.size();++i)counts[i]+=local[i];
                    progress.percent=int(99.*(done+double(++written)/blocks)/tileCount);
                }
            }catch(...){
                failed=true;std::lock_guard<std::mutex> guard(lock);
                if(!error)error=std::current_exception();
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(job.threads);
        try{for(int i=0;i<std::min(job.threads,blocks);++i)pool.emplace_back(worker);}
        catch(...){failed=true;for(auto& t:pool)t.join();throw;}
        for(auto& t:pool)t.join();
        if(error)std::rethrow_exception(error);
        require(!progress.cancel&&written==blocks,"已取消或分块未完成");
        CPLErrorReset();out.reset();flags.reset();
        require(CPLGetLastErrorType()<CE_Failure,"输出文件刷新失败");
        QJsonObject quality;int i=0;
        for(auto key:{"valid","outsideZoneOrEnvelope","missingHeight","outsideRadar","nonConvergent","invalidSource","outsideCrop"})
            quality[key]=double(counts[i++]);
        total+=counts[0];
        outputs.append(QJsonObject{{"epsg",code},{"file",power},{"mask",valid},{"width",w},{"height",h},
            {"geoTransform",QJsonArray{gt[0],step,0,gt[3],0,-step}},{"counts",quality}});
        ++done;
    }
    require(done>0&&total>0,"所选区域无有效输出，请检查分带、DEM 及源掩膜");
    report["elapsedThroughRasterMs"]=double(time.elapsed());
    report["preflightMs"]=double(planMs);
    report["rasterMs"]=double(time.elapsed()-planMs);
    report["outputs"]=outputs;report["stage"]="geometricTerrainCorrection";report["terrainCorrected"]=true;
    report["resampling"]=job.bilinear?"bilinear":"nearest";report["strict"]=job.strict;
    report["threads"]=job.threads;report["unit"]="linear power";report["radiometricFlattening"]=false;
    grd::save(tmp.filePath("rd_quality.json"),report);
    QJsonArray bands;
    for(auto value:outputs){
        auto b=value.toObject();
        b["polarization"]=report.value("polarization");
        b["layerType"]=report.value("layerType");
        b["defaultVisible"]=true;
        b["unit"]="linear power";
        bands.append(b);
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
    auto dest=QDir(job.folder).absoluteFilePath(QString(trial?"GRD_RD_TEST_":"GRD_RD_")+QUuid::createUuid().toString(QUuid::WithoutBraces));
    require(!progress.cancel,"已取消");
    require(QDir().rename(tmp.path(),dest),"无法提交地形校正目录");
    tmp.setAutoRemove(false);progress.percent=100;return dest;
}
}
