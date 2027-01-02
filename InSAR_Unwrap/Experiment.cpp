#include "../Qt_InSAR/products/ProductDirectory.h"
#include "../Qt_InSAR/domain/PhaseScope.h"
#include "Experiment.h"
#include <QRegularExpression>
#include "../Qt_InSAR/core/Task/SceneJobs.h"
#include "../Qt_InSAR/products/Provenance.h"
#include "../Qt_InSAR/algorithms/Unwrapping/QualityUnwrap.h"
#include <QtCore>
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <memory>
namespace experiment {
using Vec=std::vector<float>;
using Dataset=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
static void require(bool ok,QString message){
    if(!ok)throw std::runtime_error(message.toUtf8().constData());
}
static void writeFile(QString path,const void* ptr,qint64 size){
    QSaveFile f(path);
    require(f.open(QIODevice::WriteOnly)&&f.write(static_cast<const char*>(ptr),size)==size&&f.commit(),path);
}
static void readFile(QString path,void* ptr,qint64 size){
    QFile f(path);
    require(f.open(QIODevice::ReadOnly)&&f.size()==size&&f.read(static_cast<char*>(ptr),size)==size,"Invalid output "+path);
}
struct Grid {
    bool radar=false;
    int w=0,h=0;
    double gt[6]{};
    QByteArray crs;
    Vec load(QString path){
        Dataset d((GDALDataset*)GDALOpen(path.toUtf8(),GA_ReadOnly),GDALClose);
        double t[6]{};
        require(d&&d->GetRasterCount()==1&&(radar||(d->GetGeoTransform(t)==CE_None&&d->GetSpatialRef())), "Invalid raster "+path);
        if(!w){
            w=d->GetRasterXSize();h=d->GetRasterYSize();
            require(w>=8&&h>=8&&qint64(w)*h<=40000000,"Use a smaller ROI (8x8 to 40M pixels)");
            crs=d->GetProjectionRef();std::copy(t,t+6,gt);
        }
        OGRSpatialReference ref; if(!radar)ref.SetFromUserInput(crs.constData());
        require(w==d->GetRasterXSize()&&h==d->GetRasterYSize()&&(radar||ref.IsSame(d->GetSpatialRef()))&&
                std::equal(t,t+6,gt,[](double x,double y){return std::abs(x-y)<1e-8;}),"Grid mismatch "+path);
        auto b=d->GetRasterBand(1);Vec v(w*h);
        require(b->RasterIO(GF_Read,0,0,w,h,v.data(),w,h,GDT_Float32,0,0)==CE_None,path);
        int has=0;float nd=float(b->GetNoDataValue(&has));
        std::vector<unsigned char> mask(w*h,255);
        if(!(b->GetMaskFlags()&GMF_ALL_VALID))
            require(b->GetMaskBand()->RasterIO(GF_Read,0,0,w,h,mask.data(),w,h,GDT_Byte,0,0)==CE_None,path);
        for(int i=0;i<w*h;i++)if(!mask[i]||(has&&v[i]==nd)||!std::isfinite(v[i]))v[i]=-9999;
        return v;
    }
    void save(QString path,void* ptr,GDALDataType type){
        CPLErrorReset();
        Dataset d(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path.toUtf8(),w,h,1,type,nullptr),GDALClose);
        require(d&&(radar||(d->SetGeoTransform(gt)==CE_None&&d->SetProjection(crs)==CE_None)),path);
        auto b=d->GetRasterBand(1);
        require(b->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None&&
                b->RasterIO(GF_Write,0,0,w,h,ptr,w,h,type,0,0)==CE_None,path);
        d.reset();require(CPLGetLastErrorType()<CE_Failure,path);
    }
};
static QJsonObject compare(const Vec& x,const Vec& y,const Vec* third=nullptr){
    Vec delta;
    for(size_t i=0;i<x.size();++i)
        if(x[i]!=-9999&&y[i]!=-9999&&(!third||(*third)[i]!=-9999))delta.push_back(x[i]-y[i]);
    if(delta.empty())return {{"pixels",0}};
    std::sort(delta.begin(),delta.end());
    int n=int(delta.size());
    double offset=.5*(double(delta[n/2])+delta[(n-1)/2]),ss=0,sum=0;
    int over=0;
    for(auto& z:delta){
        double d=std::abs(z-offset);sum+=d;ss+=d*d;over+=d>3.141592653589793;z=float(d);
    }
    std::sort(delta.begin(),delta.end());
    return {{"pixels",n},{"medianOffset",offset},{"rmse",std::sqrt(ss/n)},{"mae",sum/n},
            {"p95",delta[int(.95*(n-1))]},{"p99",delta[int(.99*(n-1))]},{"overPi",over}};
}
static Vec projectMask(const Options& o,Grid& map,const Vec& valid,const Grid& radar,
                       size_t pixels,std::vector<unsigned char>& support,QJsonObject& diag){
        require(pixels<=16777216,"Index exceeds Float32 precision");
        auto index=map.load(o.lookup);
        Vec mask(pixels,-9999),land=o.water.isEmpty()?Vec(valid.size(),1):map.load(o.water);
        for(size_t i=0;i<index.size();i++)if(valid[i]==1){
            require(index[i]>=1&&index[i]<=pixels&&index[i]==std::floor(index[i]),"Bad radar index");
            require(land[i]==0||land[i]==1||land[i]==-9999,"Expected binary water mask");
            auto& z=mask[int(index[i])-1];
            if(land[i]!=1)z=0;else if(z!=0)z=1;
        }
        // Only bridge short sampling gaps between adjacent valid map observations.
        // Never overwrite a direct hit or reuse an inferred cell as a seed.
        Vec direct=mask;
        support.resize(mask.size());
        for(size_t i=0;i<mask.size();++i)support[i]=direct[i]==1?1:direct[i]==0?2:0;
        auto bridge=[&](size_t i,size_t j){
            if(valid[i]!=1||valid[j]!=1)return;
            int a=int(index[i])-1,b=int(index[j])-1;
            int x=a%radar.w,y=a/radar.w,dx=b%radar.w-x,dy=b/radar.w-y;
            if(std::max(std::abs(dx),std::abs(dy))!=2)return;
            int k=(y+dy/2)*radar.w+x+dx/2;
            if(direct[k]!=-9999)return;
            if(direct[a]!=1||direct[b]!=1){mask[k]=0;support[k]=4;return;}
            if(mask[k]!=0){mask[k]=1;support[k]=3;}
        };
        for(size_t i=0;i<valid.size();++i){
            if((i+1)%map.w)bridge(i,i+1);
            if(i+map.w<valid.size())bridge(i,i+map.w);
        }

        for(int n=0;n<=4;n++)diag[QString::number(n)]=int(std::count(support.begin(),support.end(),n));

        return mask;
}

static QString one(const Options& o,const std::atomic_bool& stop,bool radar=false,const Vec* radarMask=nullptr){
    GDALAllRegister();
    auto check=[&]{require(!stop.load(),"Cancelled");};
    require(o.threshold>=0&&o.threshold<=1&&!o.output.isEmpty(),"Invalid settings");
    QElapsedTimer timer;timer.start();
    const bool production=!o.productPol.isEmpty();
    auto tick=[&](int pct){check();if(o.progress)o.progress(pct);};
    tick(5);
    Grid grid;grid.radar=radar;
    auto tile=o.tileOnly?o.data:nullptr;
    if(tile){grid.w=tile->w;grid.h=tile->h;require(grid.w>=8&&grid.h>=8&&qint64(grid.w)*grid.h<=40000000,"Invalid tile");}
    auto p=tile?std::move(tile->phase):grid.load(o.phase),c=tile?std::move(tile->coh):grid.load(o.coherence),v=radar&&(!production||o.validity.isEmpty())?Vec(p.size(),1):tile?std::move(tile->valid):grid.load(o.validity);
    require(p.size()==size_t(grid.w)*grid.h&&p.size()==v.size()&&c.size()==p.size(),"Invalid input shape");
    auto scope=tile?QJsonObject{}:phaseScope::measure(p.data(),c.data(),v.data(),grid.w,grid.h,o.threshold);
    int waterSamples=0;double waterPower=0;
    int n=int(p.size()),land=0,excluded=0,eligible=0;
    if(radarMask)require(radarMask->size()==p.size(),"Radar dimensions changed");
    QJsonObject projection;
    Vec projectedMask;
    std::vector<unsigned char> support;
    if(!tile&&production&&radar&&!o.water.isEmpty()){
        Dataset waterDS((GDALDataset*)GDALOpen(o.water.toUtf8(),GA_ReadOnly),GDALClose);
        require(bool(waterDS),"Cannot read water mask");
        if(waterDS->GetSpatialRef()){
            Grid map;
            auto valid=map.load(o.mapValidity);
            projectedMask=projectMask(o,map,valid,grid,p.size(),support,projection);
            radarMask=&projectedMask;
        }
    }
    Vec mask=radarMask?*radarMask:o.water.isEmpty()?Vec(n,1):tile?std::move(tile->water):grid.load(o.water);
    require(mask.size()==p.size(),"Mask shape");
    if(!tile&&production&&radar){
        for(const auto& path:{o.phase,o.coherence,o.validity,radarMask?QString():o.water}){
            if(path.isEmpty())continue;
            Dataset d((GDALDataset*)GDALOpen(path.toUtf8(),GA_ReadOnly),GDALClose);
            double gt[6];
            require(d&&!d->GetSpatialRef()&&d->GetGeoTransform(gt)!=CE_None,"Radar requires native, unreferenced radar grids");
        }
    }
    std::vector<unsigned char> use(n);
    std::vector<unsigned char> reason(n);
    for(int i=0;i<n;i++){
        require(mask[i]==0||mask[i]==1||mask[i]==-9999,"Expected 1 land, 0 water");
        bool valid=v[i]==1&&std::abs(p[i])<=3.141594&&c[i]>=0&&c[i]<=1;
        reason[i]=!valid?1:mask[i]==0?2:mask[i]!=1?3:4;
        // Independent external water selection only. Avoid selecting by coherence.
        if(production&&valid&&mask[i]==0&&!radarMask&&i%grid.w%5==0&&(i/grid.w)%5==0){
            ++waterSamples;waterPower+=double(c[i])*c[i];
        }
        excluded+=valid&&mask[i]!=1;
        valid=valid&&mask[i]==1;land+=valid;
        use[i]=valid&&c[i]>0&&c[i]>=o.threshold;eligible+=use[i];
        if(!use[i])p[i]=c[i]=0;
    }
    require(eligible >= (o.absoluteComponents ? o.minimumPixels : 100),"Too few eligible pixels");
    Vec asf;
    if(!o.asf.isEmpty())asf=grid.load(o.asf);
    check();
    std::unique_ptr<productdir::Run> dir;
    if(!o.tileOnly){
        dir.reset(new productdir::Run(o.output,"S1",production?"05_UNWRAP":"05_UNWRAP_TEST",o.source.isEmpty()?o.phase:o.source,{},o.productPol));
        require(dir->isValid(),"Cannot create run directory");
        if(radar&&!production)dir->setAutoRemove(false);
    }
    const QDir work(dir?dir->path():o.output);
    std::unique_ptr<QTemporaryDir> scratch;
    if(production&&!o.tileOnly){
        scratch.reset(new QTemporaryDir(QDir(sceneJobs::cacheRoot()).filePath("solver_XXXXXX")));
        require(scratch->isValid(),"Cannot create SNAPHU cache");
    }
    auto file=[&](QString name){
        if(scratch&&(name.endsWith(".bin")||name=="run.conf"))return scratch->filePath(name);
        return work.filePath(name);
    };
    writeFile(file("phase.bin"),p.data(),4LL*n);
    writeFile(file("corr.bin"),c.data(),4LL*n);
    writeFile(file("mask.bin"),use.data(),n);
    QByteArray cfg="STATCOSTMODE DEFO\nINFILEFORMAT FLOAT_DATA\nCORRFILEFORMAT FLOAT_DATA\nOUTFILEFORMAT FLOAT_DATA\n"
        "BYTEMASKFILE mask.bin\nCONNCOMPFILE cc.bin\nCONNCOMPOUTTYPE UINT\nINITMETHOD ";
    cfg+=o.mcf?"MCF\n":"MST\n";
    if(o.tileOnly&&o.absoluteComponents){
        // Keep the same minimum irrespective of tile area. Post-check after masking.
        require(o.componentCost>=200 && o.componentCost<=400,"Invalid CONNCOMPTHRESH");
        cfg+="CONNCOMPTHRESH "+QByteArray::number(o.componentCost)+"\n";
        cfg+="VERBOSE TRUE\nMINCONNCOMPFRAC "+QByteArray::number(std::min(1.,double(o.minimumPixels)/n),'g',15)+"\nMAXNCOMPS "+QByteArray::number(o.maxComponents)+"\n";
    }
    require(o.looks>0&&std::isfinite(o.looks),"Invalid NCORRLOOKS");
    cfg+="NCORRLOOKS "+QByteArray::number(o.looks,'g',10)+"\n";
    writeFile(file("run.conf"),cfg.data(),cfg.size());
    tick(20);
    QProcess child;
    child.setWorkingDirectory(scratch?scratch->path():work.path());
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(o.exe,{"phase.bin",QString::number(grid.w),"-c","corr.bin","-f","run.conf","-o","result.bin"});
    require(child.waitForStarted(),child.errorString());
    auto sampleChild=[&]{if(o.processMemory){auto m=compute::resident(child.processId());o.processMemory(m.first,m.second);}};
    sampleChild();
    while(!child.waitForFinished(200)&&child.state()!=QProcess::NotRunning){
        sampleChild();
        if(stop){child.kill();child.waitForFinished();check();}
    }
    if(o.processMemory)o.processMemory(0,0);
    auto log=child.readAll();writeFile(file("snaphu.log"),log.data(),log.size());
    require(child.exitStatus()==QProcess::NormalExit&&!child.exitCode(),"SNAPHU failed "+QString::fromLocal8Bit(log.right(1500)));
    Vec sn(n);std::vector<unsigned> cc(n);
    readFile(file("result.bin"),sn.data(),4LL*n);
    readFile(file("cc.bin"),cc.data(),4LL*n);
    Vec raw=sn;
    for(int i=0;i<n;++i){
        if(!use[i])raw[i]=-9999;
        else require(std::isfinite(raw[i])&&raw[i]!=-9999,"Invalid raw phase");
    }
    tick(70);
    Vec forest;
    unwrap::Result r;
    if(!production)forest=p;
    if(!production)r=unwrap::solve(forest,c,grid.w,grid.h,100,[&](int){check();});
    std::vector<unsigned char> added;
    if(production){
        if(o.refineDomain && o.absoluteComponents && o.componentStats){
            // Single pass over original solver labels. Never join different islands.
            added.resize(n);
            QHash<unsigned,int> support;
            for(int k=0;k<n;++k)if(use[k]&&cc[k])++support[cc[k]];
            int recovered=0;
            for(int k=grid.w+1;k<n-grid.w-1;++k){
                if(k%grid.w==0||k%grid.w==grid.w-1||!use[k]||cc[k]||c[k]<.30||
                   std::abs(std::remainder(double(sn[k])-p[k],6.283185307179586))>.001)continue;
                unsigned id=0;int votes=0;bool reject=false;
                for(int j:{k-1,k+1,k-grid.w,k+grid.w}){
                    if(!use[j]||!cc[j]||added[j])continue;
                    if((id&&id!=cc[j])||std::abs(sn[k]-sn[j])>1.2){reject=true;break;}
                    id=cc[j];++votes;
                }
                if(reject||votes<3||support.value(id)<o.minimumPixels)continue;
                if(c[k]<.4){
                    // Only enclosed, smooth holes. Reject high phase uncertainty.
                    double g=c[k], variance=(1-g*g)/(2*o.looks*g*g);
                    if(votes!=4||variance>.55||
                       std::abs(sn[k-1]+sn[k+1]-2*sn[k])>.6||
                       std::abs(sn[k-grid.w]+sn[k+grid.w]-2*sn[k])>.6)continue;
                }
                {
                    added[k]=1;cc[k]=id;
                    recovered+=o.ownedCore.contains(k%grid.w,k/grid.w);
                }
            }
            (*o.componentStats)["recoveredCore"]=recovered;
        }
        QHash<unsigned,int> sizes;
        for(int i=0;i<n;++i)if(use[i]&&cc[i])++sizes[cc[i]];
        if(o.componentStats){
            auto &stats=*o.componentStats;
            int smallRegions=0, removed=0, labelled=0;
            for(int area:sizes){
                labelled+=area;
                if(area<o.minimumPixels){++smallRegions; removed+=area;}
            }
            const QRect core=o.ownedCore.intersected(QRect(0,0,grid.w,grid.h));
            int unlabelledCore=0, smallCore=0;
            for(int y=core.top();y<=core.bottom();++y)
                for(int x=core.left();x<=core.right();++x){
                    int k=y*grid.w+x;
                    if(!use[k])continue;
                    if(!cc[k])++unlabelledCore;
                    else if(sizes.value(cc[k])<o.minimumPixels)++smallCore;
                }
            stats["unlabelledCore"]=unlabelledCore;
            stats["smallCore"]=smallCore;
            stats["labelledRegions"]=sizes.size();
            stats["smallRegionsRemoved"]=smallRegions;
            stats["smallPixelsRemoved"]=removed;
            stats["solverUnlabelledPixels"]=eligible-labelled;
            stats["atLimit"]=sizes.size()>=o.maxComponents;
            const auto match=QRegularExpression("(\\d+) connected components formed").match(QString::fromLocal8Bit(log));
            if(match.hasMatch()){
                int formed=match.captured(1).toInt();
                stats["formed"]=formed;
                stats["truncatedRegions"]=std::max(0,formed-o.maxComponents);
            }
        }
        for(auto& id:cc)if(id&&sizes.value(id)<o.minimumPixels)id=0;
    }
    int count=0;double ss=0;
    for(int i=0;i<n;i++){
        if(!use[i])cc[i]=0;
        if(!cc[i]){sn[i]=-9999;continue;}
        require(std::isfinite(sn[i]),"Nonfinite SNAPHU result");
        double e=std::remainder(double(sn[i])-p[i],6.283185307179586);
        ss+=e*e;count++;
    }
    if(!count&&production){
        writeFile(file("failure.txt"),"No reliable components",22);
        for(auto name:{"phase.bin","corr.bin","mask.bin","result.bin","cc.bin"})QFile::remove(file(name));
        if(dir)dir->setAutoRemove(false);
        require(false,"No reliable components: "+work.path());
    }
    if(!count){
        if(dir)dir->setAutoRemove(false);
        grid.save(file("raw.tif"),raw.data(),GDT_Float32);
        require(false,QString("%1: No reliable SNAPHU components, eligible=%2. Files: %3")
            .arg(radar?"Radar":"Map").arg(eligible).arg(work.path()));
    }
    QJsonObject report{{"phase",o.phase},{"water",o.water},{"asf",o.asf},{"threshold",o.threshold},
        {"init",o.mcf?"MCF":"MST"},{"land",land},{"waterOrUnknown",excluded},{"eligible",eligible},
        {"snaphuPixels",count},{"forestPixels",r.kept},{"snaphuCoverage",double(count)/land},
        {"forestCoverage",double(r.kept)/land},{"snaphuRewrapRMSE",std::sqrt(ss/count)},
        {"forestRewrapRMSE",r.rewrapRmse},{"snaphuMinusForest",production?QJsonObject{}:compare(sn,forest)}};
    if(!asf.empty()){
        report["snaphuMinusASF"]=compare(sn,asf);
        report["forestMinusASF"]=compare(forest,asf);
        report["commonSnaphuMinusASF"]=compare(sn,asf,&forest);
        report["commonForestMinusASF"]=compare(forest,asf,&sn);
    }
    check();
    report["version"]="6.4.5.1";
    report["radar"]=radar;
    report["looksAssumed"]=o.looks;
    report["costModel"]="DEFO";
    report["coherence"]=o.coherence;
    report["validity"]=o.validity;
    report["width"]=grid.w;report["height"]=grid.h;
    QJsonObject network;
    for(auto line:log.split('\n'))if(line.startsWith("QA ")){
        auto fields=line.simplified().split(' ');
        if(fields.size()==3)network[QString::fromLatin1(fields[1])]=fields[2].toDouble();
    }
    network["instrumented"]=network.contains("finalCost")&&network.contains("initialCost");
    report["network"]=network;
    auto save=[&](QString name,auto& data,GDALDataType type){
        grid.save(file(name+".tif"),data.data(),type);
    };
    if(!production)save("raw",raw,GDT_Float32);
    std::vector<unsigned char> grade(n,o.absoluteComponents?1:0);
    QSet<unsigned> ids;
    Vec residue(n,-9999);
    int pos=0,neg=0;
    for(int i=0;i<n;i++)if(use[i]){
        if(cc[i])ids.insert(cc[i]);
        reason[i]=cc[i]?6:5;
        grade[i]=!cc[i]?1:c[i]>=.8?5:c[i]>=.6?4:c[i]>=.4?3:2;
        // Internal tile flag, stripped before publishing the coherence grade.
        if(!added.empty()&&added[i])grade[i]|=128;
        int j=i+grid.w;
        if(i%grid.w==grid.w-1||j>=n||!use[i+1]||!use[j]||!use[j+1])continue;
        constexpr double tau=6.283185307179586;
        auto edge=[&](int x,int y){return std::remainder(double(p[y])-p[x],tau);};
        residue[i]=float(std::round((edge(i,i+1)+edge(i+1,j+1)+edge(j+1,j)+edge(j,i))/tau));
        pos+=residue[i]>0;neg+=residue[i]<0;
    }
    report["componentCount"]=ids.size();report["positiveResidues"]=pos;report["negativeResidues"]=neg;
    report["excludedPixels"]=eligible-count;
    if(production){
        tick(82);
        if(!projection.isEmpty()){
            report["radarSupport"]=projection;
            if(o.diagnostics)grid.save(file("radar_support.tif"),support.data(),GDT_Byte);
        }
        for(auto key:{"forestPixels","forestCoverage","forestRewrapRMSE","snaphuMinusForest","asf"})report.remove(key);
        report["commonScope"]=scope;
        report["version"]=INSAR_VERSION;report["algorithm"]="SNAPHU";report["mapGrid"]=!radar;
        report["coherenceMin"]=o.threshold;report["regions"]=ids.size();report["kept"]=count;
        report["rewrapRmseRad"]=std::sqrt(ss/count);report["filter"]=o.filterHistory;
        report["minimumPixels"]=o.minimumPixels;report["source"]=o.source;
        report["validityMode"]=o.validity.isEmpty()?"native phase + coherence":"explicit";
        QJsonArray bands,counts;
        std::vector<unsigned char> valid(n);
        int hist[7]={};
        for(int i=0;i<n;i++){valid[i]=cc[i]!=0;++hist[reason[i]];}
        for(int k:hist)counts.append(k);
        report["reasonCounts"]=counts;
        report["validInputPixels"]=land+excluded;
        report["waterPixels"]=hist[2];report["unknownPixels"]=hist[3];
        if(!o.water.isEmpty())report["landPixels"]=land;
        report.remove("land");
        report["coverageBasis"]=o.water.isEmpty()?"valid input":"land mask";
        report["looksWaterSamples"]=waterSamples;
        if(waterSamples>=100&&waterPower>0){
            report["looksEstimate"]=waterSamples/waterPower;
            report["looksMethod"]="1/mean(coherence^2), assumes decorrelated water; diagnostic only";
        }
        report["created"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        report["elapsedMs"]=timer.elapsed();
        QString prefix=o.tileOnly?QString():("S1_"+o.productPol+"_");
        report["output"]=prefix+"unw_phase.tif";report["radarLookup"]=o.lookup;
        report["polarization"]=o.productPol;report["unit"]="rad";
        auto band=[&](QString suffix,QString type,void* data,GDALDataType dt){
            check();
            QString name=prefix+suffix+".tif";
            grid.save(file(name),data,dt);
            bands.append(QJsonObject{{"file",name},{"polarization",o.productPol},{"layerType",type},
                {"width",grid.w},{"height",grid.h},{"defaultVisible",suffix=="unw_phase"}});
        };
        band("unw_phase","phase",sn.data(),GDT_Float32);
        band("conncomp","components",cc.data(),GDT_UInt32);
        band("mask","mask",valid.data(),GDT_Byte);
        band("reliability","grade",grade.data(),GDT_Byte);
        band("reason","reason",reason.data(),GDT_Byte);
        if(o.diagnostics){
            band("raw_unw_phase","phase",raw.data(),GDT_Float32);
            band("residue","residue",residue.data(),GDT_Float32);
            for(int i=0;i<n;++i)raw[i]=cc[i]?float(std::remainder(double(sn[i])-p[i],6.283185307179586)):-9999;
            band("rewrap_error","phase",raw.data(),GDT_Float32);
        }
        tick(95);
        if(o.tileOnly){
            for(auto name:{"phase.bin","mask.bin","corr.bin","result.bin","cc.bin"})
                require(QFile::remove(file(name)),"Cannot clean "+file(name));
            return file("unw_phase.tif");
        }
        provenance::stamp(QFileInfo(file("unwrap_quality.json")).dir(),report,"UnwrappedPhase",o.source,radar);
        auto json=QJsonDocument(report).toJson();
        writeFile(file("unwrap_quality.json"),json.data(),json.size());
        QJsonObject product{{"format","QSAR-1.0"},{"schemaVersion","2.0"},{"productType","UnwrappedPhase"},{"softwareVersion",INSAR_VERSION},
            {"sourceMaster",QFileInfo(o.source).dir().dirName()},{"sourceProduct",o.source},
            {"created",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},{"bands",bands},
            {"radar",radar},{"report","unwrap_quality.json"}};
        provenance::stamp(QFileInfo(file("unwrapped.qsar")).dir(),product,"UnwrappedPhase",o.source,radar);
        auto manifest=QJsonDocument(product).toJson();
        writeFile(file("unwrapped.qsar"),manifest.data(),manifest.size());
        check();
        for(auto name:{"phase.bin","mask.bin","corr.bin","result.bin","cc.bin"})
            require(QFile::remove(file(name)),"Cannot clean "+file(name));
        if(dir)dir->setAutoRemove(false);
        return file("unwrapped.qsar");
    }
    save("reason",reason,GDT_Byte);save("grade",grade,GDT_Byte);save("residue",residue,GDT_Float32);
    auto diagnose=[&](QString name,const Vec& x,const Vec& y,QJsonObject anchor){
        if(!anchor["pixels"].toInt())return;
        double offset=anchor["medianOffset"].toDouble();
        Vec diff(n,-9999),cycles(n,-9999);
        std::vector<unsigned> labels(n);
        double sum=0;int rejected=0,over=0;
        for(int i=0;i<n;i++)if(x[i]!=-9999&&y[i]!=-9999){
            double d=double(x[i])-y[i]-offset;
            diff[i]=float(d);cycles[i]=float(std::round(d/6.283185307179586));
            if(reason[i]==5){sum+=d*d;++rejected;over+=std::abs(d)>3.141592653589793;}
        }
        if(rejected)report[name+"Rejected"]=QJsonObject{{"pixels",rejected},{"rmse",std::sqrt(sum/rejected)},{"overPi",over},{"anchor",offset}};
        QByteArray csv="id,cycles,pixels,minCol,minRow,maxCol,maxRow,rejected\n";
        int id=0,largest=0;
        for(int i=0;i<n;i++)if(!labels[i]&&cycles[i]!=0&&cycles[i]!=-9999){
            check();labels[i]=++id;std::vector<int> q{i};
            int l=grid.w,r=0,t=grid.h,b=0,excludedCount=0;
            for(size_t h=0;h<q.size();h++){
                int k=q[h],col=k%grid.w,row=k/grid.w;
                l=std::min(l,col);r=std::max(r,col);t=std::min(t,row);b=std::max(b,row);
                excludedCount+=reason[k]==5;
                for(int yy=std::max(0,row-1);yy<=std::min(grid.h-1,row+1);yy++)
                    for(int xx=std::max(0,col-1);xx<=std::min(grid.w-1,col+1);xx++){
                        int j=yy*grid.w+xx;
                        if(!labels[j]&&cycles[j]==cycles[i]){labels[j]=id;q.push_back(j);}
                    }
            }
            largest=std::max(largest,int(q.size()));
            for(int value:{id,int(cycles[i]),int(q.size()),l,t,r,b,excludedCount})csv+=QByteArray::number(value)+",";
            csv.chop(1);csv+='\n';
        }
        report[name+"Clusters"]=id;report[name+"Largest"]=largest;
        save(name+"_delta",diff,GDT_Float32);save(name+"_cycles",cycles,GDT_Float32);
        save(name+"_clusters",labels,GDT_UInt32);
        writeFile(file(name+".csv"),csv.data(),csv.size());
    };
    diagnose("networkForest",sn,forest,report["snaphuMinusForest"].toObject());
    if(!asf.empty()){
        diagnose("rawASF",raw,asf,report["snaphuMinusASF"].toObject());
        diagnose("forestASF",forest,asf,report["commonForestMinusASF"].toObject());
    }
    grid.save(file("snaphu.tif"),sn.data(),GDT_Float32);
    grid.save(file("components.tif"),cc.data(),GDT_UInt32);
    grid.save(file("forest.tif"),forest.data(),GDT_Float32);
    auto json=QJsonDocument(report).toJson();
    writeFile(file("quality.json"),json.data(),json.size());
    if(dir)dir->setAutoRemove(false);
    return work.path()+"\n"+QString::fromUtf8(json);
}

QString produce(const Options& o,const std::atomic_bool& stop){
    require(QStringList{"VV","VH","HH","HV"}.contains(o.productPol)&&o.minimumPixels>0&&
            o.asf.isEmpty()&&QDir().mkpath(o.output),"Invalid product options");
    require(QFileInfo(o.exe).isFile(),"Missing SNAPHU: "+o.exe);
    return one(o,stop,o.nativeRadar);
}

QString run(const Options& o,const std::atomic_bool& stop){
    require(!o.sweep||o.radarPhase.isEmpty(),"Radar comparison requires one threshold");
    if(!o.sweep&&o.radarPhase.isEmpty())return one(o,stop);
    GDALAllRegister();
    productdir::Run batch(o.output,"S1","08_UNWRAP_COMPARE",o.source.isEmpty()?o.phase:o.source);
    require(!o.output.isEmpty()&&batch.isValid(),"Select output directory");
    batch.setAutoRemove(false);
    Options sub=o;sub.output=batch.path();sub.sweep=false;
    Grid map;
    auto valid=map.load(o.validity);
    Vec asf;
    if(!o.asf.isEmpty())asf=map.load(o.asf);
    std::vector<unsigned char> fixed(valid.size(),1);
    QStringList paths;
    auto thresholds=o.sweep?QList<double>{.6,.5,.4,.3,.2}:QList<double>{o.threshold};
    for(double th:thresholds){
        sub.threshold=th;
        QString path=one(sub,stop).section('\n',0,0);
        paths<<path;
        auto sn=map.load(path+"/snaphu.tif"),forest=map.load(path+"/forest.tif");
        for(size_t i=0;i<fixed.size();i++)
            if(sn[i]==-9999||forest[i]==-9999||(!asf.empty()&&asf[i]==-9999))fixed[i]=0;
    }
    map.save(batch.filePath("fixed.tif"),fixed.data(),GDT_Byte);
    QJsonArray rows;
    for(int j=0;j<paths.size();j++){
        require(!stop,"Cancelled");
        auto sn=map.load(paths[j]+"/snaphu.tif"),forest=map.load(paths[j]+"/forest.tif");
        QJsonObject row{{"threshold",thresholds[j]},{"folder",QFileInfo(paths[j]).fileName()}};
        if(!asf.empty()){
            auto rest=sn;
            for(size_t i=0;i<fixed.size();i++)if(fixed[i])rest[i]=-9999;
            row["outsideFixedMinusASF"]=compare(rest,asf);
        }
        for(size_t i=0;i<fixed.size();i++)if(!fixed[i])sn[i]=forest[i]=-9999;
        row["fixedSnaphuForest"]=compare(sn,forest);
        if(!asf.empty()){
            row["fixedSnaphuASF"]=compare(sn,asf);
            row["fixedForestASF"]=compare(forest,asf);
        }
        rows.append(row);
    }
    QJsonObject result{{"fixedComparison",rows}};
    if(!o.radarPhase.isEmpty()){
        Grid radar;radar.radar=true;
        auto phase=radar.load(o.radarPhase);
        QJsonObject diag;
        std::vector<unsigned char> support;
        auto mask=projectMask(o,map,valid,radar,phase.size(),support,diag);
        Vec land=o.water.isEmpty()?Vec(valid.size(),1):map.load(o.water);
        auto index=map.load(o.lookup);
        auto jsonMask=QJsonDocument(diag).toJson();
        writeFile(batch.filePath("radar_mask.json"),jsonMask.data(),jsonMask.size());
        radar.save(batch.filePath("radar_support.tif"),support.data(),GDT_Byte);
        result["radarSupport"]=diag;
        sub.phase=o.radarPhase;sub.coherence=o.radarCoh;
        sub.asf.clear();sub.validity.clear();sub.threshold=thresholds.last();
        auto path=one(sub,stop,true,&mask).section('\n',0,0);
        auto raw=radar.load(path+"/snaphu.tif");
        Vec projected(valid.size(),-9999);
        for(size_t i=0;i<index.size();i++)if(valid[i]==1&&land[i]==1)projected[i]=raw[int(index[i])-1];
        map.save(batch.filePath("radar_on_map.tif"),projected.data(),GDT_Float32);
        auto sn=map.load(paths.last()+"/snaphu.tif");
        result["radarFolder"]=QFileInfo(path).fileName();
        result["radarThreshold"]=sub.threshold;
        result["radarMinusMap"]=compare(projected,sn);
        if(!asf.empty()){
            result["radarCommonASF"]=compare(projected,asf,&sn);
            result["mapCommonASF"]=compare(sn,asf,&projected);
        }
    }
    auto json=QJsonDocument(result).toJson();
    writeFile(batch.filePath("comparison.json"),json.data(),json.size());
    return batch.path()+"\n"+QString::fromUtf8(json);
}
}
