#include "algorithms/Los.h"
#include <QCoreApplication>
#include <QDebug>
int main(int argc,char**argv){
    QCoreApplication app(argc,argv);GDALAllRegister();
    try{
        auto args=app.arguments();if(args.size()<6)return 2;
        los::Options o;o.input=args[1];o.output=QFileInfo(o.input).absolutePath();
        o.obs=los::observation(o.input);o.roi=QRect(args[2].toInt(),args[3].toInt(),args[4].toInt(),args[5].toInt());
        if(argc==8){o.asfPhase=args[6];o.asfLos=args[7];}
        auto path=los::run(o);
        auto p=stage::read(path);
        if(p["productType"]!="LOSDisplacement"||p["processingHistory"].toArray().isEmpty())return 3;
        if(!QFileInfo::exists(stage::portable(path,o.output)))return 4;
        puts(path.toUtf8().constData());return 0;
    }catch(const std::exception&e){qWarning()<<e.what();return 1;}
}
