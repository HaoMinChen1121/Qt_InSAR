// Compile like unwrap62.cpp. Pass a geocoded directory and an output directory.
// Each run uses a unique directory. Use the third argument for the polarization.
#include "algorithms/UnwrapRaster.h"
#include <QCoreApplication>
#include <iostream>
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    auto args=app.arguments();
    if(argc<3 || argc>4)return 2;
    UnwrappingParams p;
    p.outputDir=args[2];p.polarization=argc==4?args[3]:"VV";
    auto base=QDir(args[1]).filePath("S1_"+p.polarization+"_");
    p.phasePath=base+"wrapped_phase.tif";p.coherencePath=base+"coherence.tif";
    p.concentrationPath=base+"corr.tif";
    std::cout<<"threshold,eligible,main,local,retainedRegions,edges,candidates,mainCandidates,secondLargest\n";
    for(double c:{0.45,0.50,0.55,0.60,0.65,0.70}){
        p.coherenceThreshold=c;
        auto file=unwrap::run(p,[](int){});
        QFile report(QFileInfo(file).dir().filePath("unwrap_quality.json"));
        if(!report.open(QIODevice::ReadOnly))return 1;
        auto r=QJsonDocument::fromJson(report.readAll()).object();
        std::cout<<c<<','<<r["eligible"].toInt()<<','<<r["kept"].toInt()<<','<<r["localKept"].toInt()
            <<','<<r["independentRegions"].toArray().size()<<','<<r["localEdges"].toInt()
            <<','<<r["localCycleCandidates"].toInt()<<','<<r["cycleCandidateEdges"].toInt()
            <<','<<r["secondLargestPixels"].toInt()<<std::endl;
    }
}
