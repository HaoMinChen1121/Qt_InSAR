#pragma once
#include "core/Logging/Diagnostics.h"
namespace insar {
inline QString configureGis(int argc,char **argv) {
    QString prefix=qEnvironmentVariable("INSAR_GIS",QStringLiteral("E:/GIS_QT"))+"/apps/qgis-ltr";
#ifdef Q_OS_WIN
    wchar_t exe[32768];
    auto count=GetModuleFileNameW(nullptr,exe,32768);
    if(!count||count>=32768)return {};
    auto base=QFileInfo(QString::fromWCharArray(exe,int(count))).absolutePath();
    const bool portable=QFileInfo::exists(base+"/qt-insar.portable");
    const auto gis=portable?base:qEnvironmentVariable("INSAR_GIS",QStringLiteral("E:/GIS_QT"));
    prefix=gis+"/apps/qgis-ltr";
    auto set=[](const wchar_t* key,const QString& path){
        auto value=reinterpret_cast<LPCWSTR>(path.utf16());
        _wputenv_s(key,value);
        SetEnvironmentVariableW(key,path.isEmpty()?nullptr:value);
    };
    const auto plugins=portable?base+"/plugins":gis+"/apps/Qt5/plugins";
    set(L"QGIS_PREFIX_PATH",prefix);
    set(L"QT_PLUGIN_PATH",plugins);
    set(L"QT_QPA_PLATFORM_PLUGIN_PATH",plugins+"/platforms");
    set(L"PROJ_LIB",gis+"/share/proj");
    set(L"PROJ_DATA",gis+"/share/proj");
    auto data=portable?base+"/share/gdal":qEnvironmentVariable("INSAR_GDAL_DATA",gis+"/apps/gdal/share/gdal");
    if(!portable&&!QDir(data).exists())data=gis+"/share/gdal";
    if(QDir(data).exists())set(L"GDAL_DATA",data);
    if(portable)set(L"GDAL_DRIVER_PATH","disable");
    set(L"QGIS_PLUGINPATH",QString());
    enableDiagnostics(argc,argv);
    if(qEnvironmentVariableIntValue("INSAR_CONSOLE")==1 || portable)
        qInfo()<<"QGIS prefix"<<prefix<<"GDAL data"<<data;
#endif
    return prefix;
}
}
