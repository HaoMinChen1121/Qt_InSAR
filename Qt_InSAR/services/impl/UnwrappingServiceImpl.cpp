#include "UnwrappingServiceImpl.h"
#include "../../../InSAR_Unwrap/Experiment.h"
#include <QCoreApplication>
#include "algorithms/UnwrapRaster.h"

UnwrappingServiceImpl::UnwrappingServiceImpl(QObject* parent):IUnwrappingService(parent){}
void UnwrappingServiceImpl::setParams(const UnwrappingParams& params){mParams=params;mCancelled=false;}
UnwrappingParams UnwrappingServiceImpl::params() const{return mParams;}

void UnwrappingServiceImpl::execute(){
    if(mRunning.exchange(true))return;

    QString output;
    try {
        if(mParams.snaphu){
            const auto& p=mParams;
            experiment::Options o;
            o.phase=p.phasePath;o.coherence=p.coherencePath;o.validity=p.validity;
            o.lookup=p.radarLookup;
            o.mapValidity=QFileInfo(p.source).absolutePath()+"/geocoded/S1_"+p.polarization+"_validity.tif";
            o.output=p.outputDir;o.water=p.maskPath;o.threshold=p.coherenceThreshold;
            o.nativeRadar=!p.mapGrid;o.looks=p.looks;o.mcf=p.mcf;
            o.minimumPixels=p.minRegionSize;o.productPol=p.polarization;
            o.source=p.source;o.filterHistory=p.filterHistory;o.diagnostics=p.diagnostics;
            o.exe=QCoreApplication::applicationDirPath()+"/snaphu.exe";
            o.progress=[this](int n){
                emit progressChanged(n,QStringLiteral("%1 SNAPHU · %2").arg(mParams.polarization)
                    .arg(n<20?"读取栅格":n<70?"网络流解缠":n<82?"可靠域筛选":"写入产品"));
            };
            output=experiment::produce(o,mCancelled);
            emit progressChanged(100,QStringLiteral("SNAPHU 产品完成"));
        }else output=unwrap::run(mParams,[this](int percent){
            if(mCancelled)throw std::runtime_error("Unwrap cancelled");
            emit progressChanged(percent,QStringLiteral("%1 质量引导解缠").arg(mParams.polarization));
        });
    }catch(const std::exception& e){
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    mRunning=false;
    emit finished(!output.isEmpty(),output);
}
void UnwrappingServiceImpl::cancel(){mCancelled=true;}
bool UnwrappingServiceImpl::isRunning() const{return mRunning;}
