#include "Experiment.h"
#include "../Qt_InSAR/algorithms/QualityUnwrap.h"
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
    int w=0,h=0;
    double gt[6]{};
    QByteArray crs;
    Vec load(QString path){
        Dataset d((GDALDataset*)GDALOpen(path.toUtf8(),GA_ReadOnly),GDALClose);
        double t[6];
        require(d&&d->GetRasterCount()==1&&d->GetGeoTransform(t)==CE_None&&d->GetSpatialRef(), "Invalid raster "+path);
        if(!w){
            w=d->GetRasterXSize();h=d->GetRasterYSize();
            require(w>=8&&h>=8&&qint64(w)*h<=40000000,"Use a smaller ROI (8x8 to 40M pixels)");
            crs=d->GetProjectionRef();std::copy(t,t+6,gt);
        }
        OGRSpatialReference ref(crs.constData());
        require(w==d->GetRasterXSize()&&h==d->GetRasterYSize()&&ref.IsSame(d->GetSpatialRef())&&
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
        require(d&&d->SetGeoTransform(gt)==CE_None&&d->SetProjection(crs)==CE_None,path);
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
QString run(const Options& o,const std::atomic_bool& stop){
    GDALAllRegister();
    auto check=[&]{require(!stop.load(),"Cancelled");};
    require(o.threshold>=0&&o.threshold<=1&&!o.output.isEmpty(),"Invalid settings");
    Grid grid;
    auto p=grid.load(o.phase),c=grid.load(o.coherence),v=grid.load(o.validity);
    int n=int(p.size()),land=0,excluded=0,eligible=0;
    Vec mask=o.water.isEmpty()?Vec(n,1):grid.load(o.water);
    std::vector<unsigned char> use(n);
    for(int i=0;i<n;i++){
        require(mask[i]==0||mask[i]==1||mask[i]==-9999,"Expected 1 land, 0 water");
        bool valid=v[i]==1&&std::abs(p[i])<=3.141594&&c[i]>=0&&c[i]<=1;
        excluded+=valid&&mask[i]!=1;
        valid=valid&&mask[i]==1;land+=valid;
        use[i]=valid&&c[i]>0&&c[i]>=o.threshold;eligible+=use[i];
        if(!use[i])p[i]=c[i]=0;
    }
    require(eligible>=100,"Too few eligible pixels");
    Vec asf;
    if(!o.asf.isEmpty())asf=grid.load(o.asf);
    check();
    QTemporaryDir dir(QDir(o.output).absoluteFilePath("unwrap644_XXXXXX"));
    require(dir.isValid(),"Cannot create run directory");
    auto file=[&](QString name){return dir.filePath(name);};
    writeFile(file("phase.bin"),p.data(),4LL*n);
    writeFile(file("corr.bin"),c.data(),4LL*n);
    writeFile(file("mask.bin"),use.data(),n);
    QByteArray cfg="STATCOSTMODE DEFO\nINFILEFORMAT FLOAT_DATA\nCORRFILEFORMAT FLOAT_DATA\nOUTFILEFORMAT FLOAT_DATA\n"
        "BYTEMASKFILE mask.bin\nCONNCOMPFILE cc.bin\nCONNCOMPOUTTYPE UINT\nINITMETHOD ";
    cfg+=o.mcf?"MCF\n":"MST\n";
    writeFile(file("run.conf"),cfg.data(),cfg.size());
    QProcess child;
    child.setWorkingDirectory(dir.path());
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(o.exe,{"phase.bin",QString::number(grid.w),"-c","corr.bin","-f","run.conf","-o","result.bin"});
    require(child.waitForStarted(),child.errorString());
    while(!child.waitForFinished(200)&&child.state()!=QProcess::NotRunning){
        if(stop){child.kill();child.waitForFinished();check();}
    }
    auto log=child.readAll();writeFile(file("snaphu.log"),log.data(),log.size());
    require(child.exitStatus()==QProcess::NormalExit&&!child.exitCode(),"SNAPHU failed "+QString::fromLocal8Bit(log.right(1500)));
    Vec sn(n);std::vector<unsigned> cc(n);
    readFile(file("result.bin"),sn.data(),4LL*n);
    readFile(file("cc.bin"),cc.data(),4LL*n);
    Vec forest=p;
    auto r=unwrap::solve(forest,c,grid.w,grid.h,100,[&](int){check();});
    int count=0;double ss=0;
    for(int i=0;i<n;i++){
        if(!use[i])cc[i]=0;
        if(!cc[i]){sn[i]=-9999;continue;}
        require(std::isfinite(sn[i]),"Nonfinite SNAPHU result");
        double e=std::remainder(double(sn[i])-p[i],6.283185307179586);
        ss+=e*e;count++;
    }
    require(count>0,"No reliable SNAPHU components");
    QJsonObject report{{"phase",o.phase},{"water",o.water},{"asf",o.asf},{"threshold",o.threshold},
        {"init",o.mcf?"MCF":"MST"},{"land",land},{"waterOrUnknown",excluded},{"eligible",eligible},
        {"snaphuPixels",count},{"forestPixels",r.kept},{"snaphuCoverage",double(count)/land},
        {"forestCoverage",double(r.kept)/land},{"snaphuRewrapRMSE",std::sqrt(ss/count)},
        {"forestRewrapRMSE",r.rewrapRmse},{"snaphuMinusForest",compare(sn,forest)}};
    if(!asf.empty()){
        report["snaphuMinusASF"]=compare(sn,asf);
        report["forestMinusASF"]=compare(forest,asf);
        report["commonSnaphuMinusASF"]=compare(sn,asf,&forest);
        report["commonForestMinusASF"]=compare(forest,asf,&sn);
    }
    check();
    grid.save(file("snaphu.tif"),sn.data(),GDT_Float32);
    grid.save(file("components.tif"),cc.data(),GDT_UInt32);
    grid.save(file("forest.tif"),forest.data(),GDT_Float32);
    auto json=QJsonDocument(report).toJson();
    writeFile(file("quality.json"),json.data(),json.size());
    dir.setAutoRemove(false);
    return dir.path()+"\n"+QString::fromUtf8(json);
}
}
