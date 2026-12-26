#include "services/impl/FilterServiceImpl.h"
#include "domain/Stage.h"
#include "dataaccess/impl/QsarIO.h"
#include "algorithms/RadarGeocode.h"
#include <QCoreApplication>
#include <QDebug>
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);GDALAllRegister();
 if(argc!=3)return 2;
 try{
    QString root=argv[1],path;
    if(QString(argv[2])=="nearest"){path=radarGeo::run(root,[](int){},false);}
    else if(QString(argv[2])=="geo"){
        path=radarGeo::run(root,[](int){},true);
    }else{
        FilterServiceImpl service;FilterParams p;
        p.outputDir=root;p.inputProductId=root+"/interferogram.qsar";
        p.complexPath=root+"/radar/S1_VV_ifg.tif";
        QObject::connect(&service,&IProcessingService::finished,[&](bool,QString f){path=f;});
        QObject::connect(&service,&IProcessingService::errorOccurred,[](QString m){qWarning()<<m;});
        service.setParams(p);service.execute();
    }
    auto product=QsarIO::read(path);
    stage::ensure(product.bands.size()>=4,"Missing bands");
    for(auto b:product.bands)stage::ensure(QFileInfo(b.file).isFile(),b.file);
    qInfo()<<path<<stage::archive(path);
 }catch(std::exception& e){qWarning()<<e.what();return 1;}
}
