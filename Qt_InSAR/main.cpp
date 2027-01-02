#include <QThreadPool>
#include "algorithms/Compute.h"
#include "domain/spatial/SpatialRuntime.h"
#include "domain/Version.h"
#include "mainwindow.h"
#include "controllers/ApplicationController.h"
#include "controllers/WorkerManager.h"
#include "algorithms/SimdMath.h"
#include "services/registration/steps/DataReader.h"
#include <qgsapplication.h>
#include <gdal_priv.h>
#include <QDebug>
#include <QDir>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
static void enableDiagnostics(int argc,char** argv)
{
    bool enabled=qEnvironmentVariableIntValue("INSAR_CONSOLE")==1;
    for(int i=1;i<argc;++i){
        if(!std::strcmp(argv[i],"--console"))enabled=true;
        if(!std::strcmp(argv[i],"--no-console"))enabled=false;
    }
    if(!enabled)return;
    if(!GetConsoleCP()&&!AttachConsole(ATTACH_PARENT_PROCESS)&&!AllocConsole())return;
    FILE* stream=nullptr;

    if(freopen_s(&stream,"CONOUT$","w",stderr))return;
    freopen_s(&stream,"CONOUT$","w",stdout);
    qInstallMessageHandler([](QtMsgType type,const QMessageLogContext& ctx,const QString& text){
        const auto line=qFormatLogMessage(type,ctx,text)+QStringLiteral("\r\n");
        auto chars=reinterpret_cast<LPCWSTR>(line.utf16());
        DWORD n=0;
        WriteConsoleW(GetStdHandle(STD_ERROR_HANDLE),chars,DWORD(line.size()),&n,nullptr);
        if(IsDebuggerPresent())OutputDebugStringW(chars);
    });
    qInfo()<<"Qt_InSAR" << INSAR_VERSION << "Qt runtime" << qVersion()
           << "Qt headers" << QT_VERSION_STR << "GDAL" << GDALVersionInfo("RELEASE_NAME");
    for(auto name:{L"Qt5Core.dll",L"Qt5Widgets.dll",L"qgis_core.dll",L"qgis_gui.dll",L"SARibbonBar.dll"}){
        auto module=GetModuleHandleW(name);
        wchar_t file[32768];
        if(module){
            auto len=GetModuleFileNameW(module,file,32768);
            if(len && len<32768)qInfo().noquote()<<QString::fromWCharArray(file,int(len));
        }
    }
}
#endif

int main(int argc, char *argv[])
{
    QString prefix=qEnvironmentVariable("INSAR_GIS",QStringLiteral("E:/GIS_QT"))+"/apps/qgis-ltr";
#ifdef Q_OS_WIN
    wchar_t exe[32768];
    auto count=GetModuleFileNameW(nullptr,exe,32768);
    if(!count||count>=32768)return 2;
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
    GDALAllRegister();
    CPLSetConfigOption("GDAL_CACHEMAX", "512");
    CPLSetConfigOption("GDAL_NUM_THREADS", "ALL_CPUS");

    sar::gSimdLevel = sar::detectSimdLevel();
    qDebug() << "[SIMD] detected level:" << static_cast<int>(sar::gSimdLevel)
             << "(0=Scalar 1=SSE2 2=AVX2   max=" << static_cast<int>(sar::kMaxSimd) << ")";
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QgsApplication app(argc, argv, true);
    auto pool=QThreadPool::globalInstance();
    pool->setMaxThreadCount(compute::policy().budget());
    QCoreApplication::setApplicationVersion(INSAR_VERSION);
    QgsApplication::setApplicationName("InSAR Processor");
    QgsApplication::setPrefixPath(prefix, true);
    QgsApplication::initQgis();
    qInfo().noquote()<<spatial::runtimeReport();

    // 清空 profiling 文件 (在 QApp 创建之后)
    QString exeDir = QCoreApplication::applicationDirPath();
    for (const auto& fn : {"profile_coarse.txt", "profile_fine.txt", "profile_sinc.txt"})
        QFile(exeDir + "/" + fn).remove();

    int ret;
    {
    MainWindow mainWindow;
    ApplicationController controller(&mainWindow);
    mainWindow.setAppController(&controller);
    controller.initialize();
    mainWindow.show();

    ret = app.exec();
    controller.shutdown();
    mainWindow.setAppController(nullptr);
    } // Release controller and widgets before provider teardown.
    QgsApplication::exitQgis();
    GDALDestroyDriverManager();
    DataReader::cleanupExtracted();
    return ret;
}
