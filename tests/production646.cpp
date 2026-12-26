#include "../Qt_InSAR/algorithms/RadarGeocode.h"
#include "Experiment.h"
#include <QtCore>
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 if(argc!=5)return 2;
 experiment::Options o;
 QString base=QString::fromLocal8Bit(argv[1])+"/S1_VV_";
 o.exe=argv[2];o.output=argv[3];o.productPol="VV";
 o.nativeRadar=QString(argv[4])=="radar";
 o.phase=base+"wrapped_phase.tif";o.coherence=base+"coherence.tif";
 if(!o.nativeRadar)o.validity=base+"validity.tif";
 o.water=qEnvironmentVariable("WATER646");
 o.lookup=qEnvironmentVariable("LOOKUP646");o.mapValidity=qEnvironmentVariable("VALID646");
 if(o.nativeRadar)o.validity=qEnvironmentVariable("NATIVE646");
 o.diagnostics=qEnvironmentVariableIsSet("DIAG646");
 std::atomic_bool stop{false};
 try{auto path=experiment::produce(o,stop);qInfo()<<path;
 if(o.nativeRadar&&qEnvironmentVariableIsSet("GEO646"))qInfo()<<radarGeo::run(QFileInfo(path).dir().filePath("S1_VV_unw_phase.tif"),[](int){});}catch(std::exception& e){qWarning()<<e.what();return 1;}
}
