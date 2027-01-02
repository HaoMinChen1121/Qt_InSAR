#include "services/Geocoding/GeocodingServiceImpl.h"
#include "algorithms/Geocoding/RadarGeocode.h"
GeocodingServiceImpl::GeocodingServiceImpl(QObject* parent):IGeocodingService(parent){}
void GeocodingServiceImpl::setParams(const GeocodingParams& p){mParams=p;}
GeocodingParams GeocodingServiceImpl::params()const{return mParams;}
void GeocodingServiceImpl::execute(){
    if(mRunning.exchange(true))return;
    cancelled=false;
    QString output;
    try {
        output=radarGeo::run(mParams.radarPhase,[this](int percent){
            if(cancelled)throw std::runtime_error("操作已取消");
            emit progressChanged(percent,QStringLiteral("解缠相位地理编码"));
        },mParams.phaseSampling==GeocodingParams::PhaseSampling::ComponentBilinear,mParams.targetEpsg);
    }catch(const std::exception& e){emit errorOccurred(tr("地理编码未完成：")+QString::fromUtf8(e.what()));}
    mRunning=false;emit finished(!output.isEmpty(),output);
}
void GeocodingServiceImpl::cancel(){cancelled=true;}
bool GeocodingServiceImpl::isRunning()const{return mRunning;}
