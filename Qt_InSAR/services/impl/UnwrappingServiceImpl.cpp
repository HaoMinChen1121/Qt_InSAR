#include "UnwrappingServiceImpl.h"
#include "algorithms/UnwrapRaster.h"

UnwrappingServiceImpl::UnwrappingServiceImpl(QObject* parent):IUnwrappingService(parent){}
void UnwrappingServiceImpl::setParams(const UnwrappingParams& params){mParams=params;}
UnwrappingParams UnwrappingServiceImpl::params() const{return mParams;}

void UnwrappingServiceImpl::execute(){
    if(mRunning.exchange(true))return;
    mCancelled=false;
    QString output;
    try {
        output=unwrap::run(mParams,[this](int percent){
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
