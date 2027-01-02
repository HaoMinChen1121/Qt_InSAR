#include "../../domain/ProductDirectory.h"
#include "algorithms/RifgBaseline.h"
#include "algorithms/RifgInput.h"
#include "domain/PhaseScope.h"
#include "FilterServiceImpl.h"
#include "domain/Stage.h"

#include "domain/product/ProductManager.h"
#include "domain/SarComplexTypes.h"
#include "algorithms/GoldsteinFilter.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

FilterServiceImpl::FilterServiceImpl(QObject* parent)
    : IFilterService(parent) {}

void FilterServiceImpl::setParams(const FilterParams& params) { mParams = params;mCancelled=false; }
FilterParams FilterServiceImpl::params() const { return mParams; }

void FilterServiceImpl::preview()
{
    // TODO: 512×512 子集快速预览 (Phase 5)
    emit previewReady(QString());
}

#include <QTemporaryDir>
#include <memory>
#include <stdexcept>
void FilterServiceImpl::execute(){
    if(mRunning.exchange(true))return;

    QString output;
    try{
        GDALAllRegister();
        auto check=[&](bool ok){
            if(mCancelled)throw std::runtime_error("Filter cancelled");
            if(!ok)throw std::runtime_error("Goldstein filter or raster I/O failed");
        };
        using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
        using Z=std::complex<float>;
        const bool nisar=!mParams.rifgWindow.isNull();
        int w=mParams.rifgWindow.width(),h=mParams.rifgWindow.height();
        rifg::Data data;
        if(nisar){
            data=rifg::load(mParams.inputProductId,mParams.polarization,mParams.rifgWindow,mParams.rifgAmplitude,mParams.looksWindow);
        }else{
        DS src(static_cast<GDALDataset*>(GDALOpen(mParams.complexPath.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        double geo[6];
        check(src && src->GetRasterCount()==1 && !src->GetSpatialRef() && src->GetGeoTransform(geo)!=CE_None &&
              src->GetRasterBand(1)->GetRasterDataType()==GDT_CFloat32);
        w=src->GetRasterXSize();h=src->GetRasterYSize();
        check(w>0 && h>0 && qint64(w)*h<=100000000);
        
        auto& raw=data.raw;raw.resize(w*h);
        check(src->GetRasterBand(1)->RasterIO(GF_Read,0,0,w,h,raw.data(),w,h,GDT_CFloat32,0,0)==CE_None);
        for(auto& z:raw)if(!std::isfinite(std::norm(z)))z=Z{};
        }
        auto& raw=data.raw;
        emit progressChanged(10,QStringLiteral("雷达网格 Goldstein 滤波"));
        auto filtered=sar::goldsteinFilter(raw.data(),w,h,mParams.goldsteinAlpha,mParams.goldsteinWindowSize,5,4096,
            [&](int percent){check(true);emit progressChanged(10+percent*6/10,QStringLiteral("Goldstein 滤波"));},nisar&&mParams.rifgAmplitude);
        check(filtered.size()==raw.size());
        std::vector<float> phase(w*h,-9999);
        for(int i=0;i<w*h;++i){
            if(raw[i]==Z{} || !std::isfinite(std::norm(filtered[i])))filtered[i]=Z{};
            if(filtered[i]!=Z{})phase[i]=std::arg(filtered[i]);
        }
        QString path=mParams.outputDir.isEmpty()?QFileInfo(mParams.inputProductId).absolutePath():mParams.outputDir;
        check(QDir().mkpath(path));
        productdir::Run dir(path,nisar?"NISAR":"S1","04_FILTER",mParams.inputProductId,{},mParams.polarization);check(dir.isValid());
        const QString pol=mParams.polarization;
        const QString prefix=(nisar?"NISAR_"+data.history["frequency"].toString()+"_":QStringLiteral("S1_"))+pol+"_";
        QString base=dir.filePath(prefix+"ifg_filtered");
        auto save=[&](QString file,GDALDataType type,void* data){
            auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");check(driver!=nullptr);
            DS dst(driver->Create(file.toUtf8().constData(),w,h,1,type,nullptr),GDALClose);
            check(bool(dst));
            auto b=dst->GetRasterBand(1);
            check(b->SetNoDataValue(type==GDT_Float32?-9999:0)==CE_None);
            check(b->RasterIO(GF_Write,0,0,w,h,data,w,h,type,0,0)==CE_None);
            CPLErrorReset();dst.reset();check(CPLGetLastErrorType()<CE_Failure);
        };
        if(mParams.saveComplex)save(base+".tif",GDT_CFloat32,filtered.data());
        save(base+"_phase.tif",GDT_Float32,phase.data());
        std::vector<Z>().swap(filtered);
        const auto parent=QFileInfo(mParams.inputProductId).absoluteDir();
        QJsonArray bands;
        auto add=[&](QString file,QString type,bool visible=false){
            auto item=stage::band(file,pol,type,w,h,visible);
            if(nisar){
                item["subSwath"]=data.history["frequency"];
                item["unit"]=type=="phase"?"rad":"1";
            }
            bands.append(item);
        };
        add(prefix+"ifg_filtered_phase.tif","phase",true);
        if(mParams.saveComplex)add(prefix+"ifg_filtered.tif","complex");
        if(nisar){
            save(dir.filePath(prefix+"coh.tif"),GDT_Float32,data.coherence.data());
            add(prefix+"coh.tif","coherence");
            std::vector<float>().swap(data.coherence);
        }else for(QString key:QStringList{"coh","corr","validity"}){
            QString file=prefix+key+".tif",source=parent.filePath("radar/"+file);
            if(!QFileInfo(source).isFile()&&key!="coh")continue;
            stage::ensure(QFile::copy(source,dir.filePath(file)),source);
            add(file,key=="coh"?"coherence":key=="corr"?"phase_concentration":"validity");
        }
        check(true);
        // Compare wrapped edge increments only where both phases exist.
        int common=0,rawCount=0,before=0,after=0,cells=0,edges=0;
        double change=0,grad0=0,grad1=0;
        auto wrap=[](double a){return std::remainder(a,6.283185307179586);};
        auto okPixel=[&](int i){return phase[i]!=-9999;};
        for(int i=0;i<w*h;i++){
            if(!(i%1048576)){check(true);emit progressChanged(72+int(qint64(i)*20/(w*h)),QStringLiteral("滤波残差统计"));}
            rawCount+=raw[i]!=Z{};
            if(!okPixel(i))continue;
            ++common;
            double d=wrap(double(phase[i])-std::arg(raw[i]));change+=d*d;
            if(i%w==0||i<w||!okPixel(i-1)||!okPixel(i-w)||!okPixel(i-w-1))continue;
            ++cells;
            int ring[]={i,i-1,i-w-1,i-w,i};
            double a=0,b=0;
            for(int j=0;j<4;++j){
                int u=ring[j],v=ring[j+1];
                double r=wrap(double(std::arg(raw[u]))-std::arg(raw[v]));
                double f=wrap(double(phase[u])-phase[v]);
                a+=r;b+=f;
                grad0+=r*r;grad1+=f*f;++edges;
            }
            before+=std::abs(a)>3.141592653589793;after+=std::abs(b)>3.141592653589793;
        }
        QJsonObject qa{{"inputNonzero",rawCount},{"commonPixels",common},{"commonCells",cells}};
        if(nisar)qa["rifg"]=data.history;
        if(common)qa["wrappedChangeRmseRad"]=std::sqrt(change/common);
        if(edges){
            qa["residuesBefore"]=before;qa["residuesAfter"]=after;
            qa["cellEdgeRmsBeforeRad"]=std::sqrt(grad0/edges);
            qa["cellEdgeRmsAfterRad"]=std::sqrt(grad1/edges);
            if(before)qa["residueReductionPercent"]=100.*(before-after)/before;
        }
        if(nisar)qa["xj_regression"]=rifg::baseline(mParams,qa);
        auto readGrid=[&](QString key){
            std::vector<float> values(w*h,1.f);
            auto path=dir.filePath(prefix+key+".tif");
            if(!QFileInfo::exists(path)&&key=="validity")return values;
            DS d(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
            check(d&&d->GetRasterCount()==1&&d->GetRasterXSize()==w&&d->GetRasterYSize()==h&&
                d->GetRasterBand(1)->RasterIO(GF_Read,0,0,w,h,values.data(),w,h,GDT_Float32,0,0)==CE_None);
            return values;
        };
        auto coherence=readGrid("coh"),validity=nisar?std::vector<float>{}:readGrid("validity");
        check(true);
        auto scope=phaseScope::measure(phase.data(),coherence.data(),nisar?nullptr:validity.data(),w,h,mParams.coherenceThreshold);
        for(int i=0;i<w*h;i++)if(phase[i]!=-9999)phase[i]=std::arg(raw[i]);
        check(true);
        auto pre=phaseScope::measure(phase.data(),coherence.data(),nisar?nullptr:validity.data(),w,h,mParams.coherenceThreshold);
        scope["residuesBefore"]=pre["residues"].toInt();
        stage::publish(QDir(dir.path()),"filtered","FilteredPhase",mParams.inputProductId,true,bands,
            {{"polarization",pol},{"width",w},{"height",h},{"filter","Goldstein"},
             {"commonScope",scope},{"filterQuality",qa},{"filterAlpha",mParams.goldsteinAlpha},{"filterWindow",mParams.goldsteinWindowSize},
             {"radarLookup",nisar?QString():parent.filePath("geocoded/"+prefix+"radar_index.tif")},{"unit","rad"}});
        check(true);
        if(nisar){
            auto manifest=stage::read(dir.filePath("filtered.qsar"));
            check(!manifest.isEmpty());
            manifest["nisar"]=data.history;
            stage::save(dir.filePath("filtered.qsar"),manifest);
        }
        emit progressChanged(100,QStringLiteral("滤波产品已写入"));
        dir.setAutoRemove(false);
        output=dir.filePath("filtered.qsar");
    }catch(const std::exception& e){emit errorOccurred(QString::fromUtf8(e.what()));}
    mRunning=false;
    emit finished(!output.isEmpty(),output);
}
void FilterServiceImpl::cancel(){mCancelled=true;}
bool FilterServiceImpl::isRunning() const{return mRunning;}
