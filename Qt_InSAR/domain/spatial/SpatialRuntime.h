#pragma once
#include <gdal.h>
#include <ogr_srs_api.h>
#include <cpl_string.h>
#include <QStringList>
#include <QFileInfo>
namespace spatial {
inline QString runtimeReport(){
    int a=0,b=0,c=0;
    OSRGetPROJVersion(&a,&b,&c);
    QStringList dirs,db;
    char** paths=OSRGetPROJSearchPaths();
    for(int i=0;paths&&paths[i];++i){
        QString path=QString::fromUtf8(paths[i]);
        dirs<<path;
        QFileInfo file(path+"/proj.db");
        if(file.isFile()&&file.isReadable())db<<file.absoluteFilePath();
    }
    CSLDestroy(paths);
    return QString("GDAL %1 | PROJ %2.%3.%4 | network=%5 | GDAL_DATA=%6 | PROJ search=%7 | readable proj.db=%8")
        .arg(QString::fromUtf8(GDALVersionInfo("RELEASE_NAME"))).arg(a).arg(b).arg(c)
        .arg(OSRGetPROJEnableNetwork()).arg(QString::fromUtf8(CPLGetConfigOption("GDAL_DATA","default")))
        .arg(dirs.join(" ; ")).arg(db.isEmpty()?QStringLiteral("not found in search paths"):db.join(" ; "));
}
}
