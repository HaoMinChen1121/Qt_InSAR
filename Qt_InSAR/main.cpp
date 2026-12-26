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

int main(int argc, char *argv[])
{
    QString prefix=qEnvironmentVariable("INSAR_GIS",QStringLiteral("E:/GIS_QT"))+"/apps/qgis-ltr";
#ifdef Q_OS_WIN
    wchar_t exe[32768];
    auto count=GetModuleFileNameW(nullptr,exe,32768);
    if(!count||count>=32768)return 2;
    auto base=QFileInfo(QString::fromWCharArray(exe,int(count))).absolutePath();
    if(QFileInfo::exists(base+"/qt-insar.portable")){
        prefix=base+"/apps/qgis-ltr";
        auto set=[](const wchar_t* key,const QString& path){
            SetEnvironmentVariableW(key,reinterpret_cast<LPCWSTR>(path.utf16()));
            _wputenv_s(key,reinterpret_cast<LPCWSTR>(path.utf16()));
        };
        set(L"QGIS_PREFIX_PATH",prefix);
        set(L"QT_PLUGIN_PATH",base+"/plugins");
        set(L"QT_QPA_PLATFORM_PLUGIN_PATH",base+"/plugins/platforms");
        set(L"PROJ_LIB",base+"/share/proj");
        set(L"PROJ_DATA",base+"/share/proj");
        set(L"GDAL_DATA",base+"/share/gdal");
        set(L"GDAL_DRIVER_PATH","disable");
        set(L"QGIS_PLUGINPATH",QString());
    }
#endif
    GDALAllRegister();
    CPLSetConfigOption("GDAL_CACHEMAX", "512");
    CPLSetConfigOption("GDAL_NUM_THREADS", "ALL_CPUS");

    sar::gSimdLevel = sar::detectSimdLevel();
    qDebug() << "[SIMD] detected level:" << static_cast<int>(sar::gSimdLevel)
             << "(0=Scalar 1=SSE2 2=AVX2   max=" << static_cast<int>(sar::kMaxSimd) << ")";
    QgsApplication app(argc, argv, true);
    QCoreApplication::setApplicationVersion(INSAR_VERSION);
    QgsApplication::setApplicationName("InSAR Processor");
    QgsApplication::setPrefixPath(prefix, true);
    QgsApplication::initQgis();

    // 清空 profiling 文件 (在 QApp 创建之后)
    QString exeDir = QCoreApplication::applicationDirPath();
    for (const auto& fn : {"profile_coarse.txt", "profile_fine.txt", "profile_sinc.txt"})
        QFile(exeDir + "/" + fn).remove();

    MainWindow mainWindow;
    ApplicationController controller(&mainWindow);
    mainWindow.setAppController(&controller);
    controller.initialize();
    mainWindow.show();

    int ret = app.exec();
    QgsApplication::exitQgis();
    GDALDestroyDriverManager();
    DataReader::cleanupExtracted();
    return ret;
}
