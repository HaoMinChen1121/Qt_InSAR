#include <QIcon>
#include <QThreadPool>
#include "core/Compute/Compute.h"
#include "core/Utilities/SpatialRuntime.h"
#include "core/Utilities/Version.h"
#include "ui/mainwindow.h"
#include "ui/Progress/ComputePanel.h"
#include "app/ApplicationController.h"
#include "core/Task/WorkerManager.h"
#include "core/Utilities/SimdMath.h"
#include "algorithms/Registration/steps/DataReader.h"
#include <qgsapplication.h>
#include <gdal_priv.h>
#include <QDebug>
#include <QDir>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include "app/Configuration/GisRuntime.h"

int main(int argc, char *argv[])
{
    const auto prefix=insar::configureGis(argc,argv);
    if(prefix.isEmpty()) return 2;
    GDALAllRegister();
    CPLSetConfigOption("GDAL_CACHEMAX", "512");
    CPLSetConfigOption("GDAL_NUM_THREADS", "ALL_CPUS");

    sar::gSimdLevel = sar::detectSimdLevel();
    qDebug() << "[SIMD] detected level:" << static_cast<int>(sar::gSimdLevel)
             << "(0=Scalar 1=SSE2 2=AVX2   max=" << static_cast<int>(sar::kMaxSimd) << ")";
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QgsApplication app(argc, argv, true);
    compute::monitorPresenter.store(&compute::showMonitor);
    auto pool=QThreadPool::globalInstance();
    pool->setMaxThreadCount(compute::policy().budget());
    QCoreApplication::setApplicationVersion(INSAR_VERSION);
    QgsApplication::setApplicationName("InSAR Processor");
    QgsApplication::setPrefixPath(prefix, true);
    QgsApplication::initQgis();
    QgsApplication::setWindowIcon(QIcon(":/brand/app.ico"));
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
