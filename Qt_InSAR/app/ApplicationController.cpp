#include "app/ApplicationController.h"
#include "core/Task/WorkerManager.h"
#include "domain/spatial/PixelGrid.h"
#include "renderers/Sentinel1RasterProvider.h"
#include "renderers/InSarTiffRasterProvider.h"
#include "sensors/Sentinel1/SentinelZipProduct.h"
#include "services/Registration/RegistrationServiceImpl.h"
#include "services/Interferometry/InterferogramServiceImpl.h"
#include "services/Filtering/FilterServiceImpl.h"
#include "services/Unwrapping/UnwrappingServiceImpl.h"
#include "services/Geocoding/GeocodingServiceImpl.h"
#include "ui/mainwindow.h"
#include "ui/Map/MapCanvasWidget.h"
#include <qgsproviderregistry.h>
#include <qgsproject.h>
#include <qgsmapcanvas.h>

ApplicationController::ApplicationController(MainWindow* mainWindow, QObject* parent)
    : QObject(parent), mMainWindow(mainWindow)
{
    mWorkerManager = new WorkerManager(this);
    createServices();
}

ApplicationController::~ApplicationController() { shutdown(); }

void ApplicationController::initialize()
{
    // 注册自定义栅格 Provider: Sentinel-1 ZIP 直接读取 + 本项目输出 GeoTIFF
    QgsProviderRegistry::instance()->registerProvider(
        new Sentinel1ProviderMetadata());
    QgsProviderRegistry::instance()->registerProvider(
        new InSarTiffProviderMetadata());
    wireConnections();
}

void ApplicationController::createServices()
{
    mRegistrationSvc = std::make_unique<RegistrationServiceImpl>(this);
    mInterferogramSvc = std::make_unique<InterferogramServiceImpl>(this);
    mFilterSvc = std::make_unique<FilterServiceImpl>(this);
    mUnwrappingSvc = std::make_unique<UnwrappingServiceImpl>(this);
    mGeocodingSvc = std::make_unique<GeocodingServiceImpl>(this);
    // Product 驱动: 滤波按 productId 经注册表解析输入
    static_cast<FilterServiceImpl*>(mFilterSvc.get())->setProductManager(&mProductManager);
}

void ApplicationController::wireConnections()
{
    connectProcessing();
    connectSpatialControls();
    connectRadarViews();
    connectLayerImport();
    connectLayerEvents();
}

IRegistrationService* ApplicationController::registrationService() const
{ return mRegistrationSvc.get(); }
IInterferogramService* ApplicationController::interferogramService() const
{ return mInterferogramSvc.get(); }
IFilterService* ApplicationController::filterService() const
{ return mFilterSvc.get(); }
IUnwrappingService* ApplicationController::unwrappingService() const
{ return mUnwrappingSvc.get(); }
IGeocodingService* ApplicationController::geocodingService() const
{ return mGeocodingSvc.get(); }

void ApplicationController::beginExit()
{
    if (mShuttingDown) return;
    mShuttingDown = true;
    mProbe.reset();mProbeId.clear();
    mStopUnwrap=true;
    mPendingFilterPols.clear();
    if(mFilterSvc)mFilterSvc->cancel();
    if(mUnwrappingSvc)mUnwrappingSvc->cancel();
    if(mInterferogramSvc)mInterferogramSvc->cancel();
    if(mRegistrationSvc)mRegistrationSvc->cancel();
    if(mGeocodingSvc)mGeocodingSvc->cancel();
    if(auto c=mMainWindow->mapCanvasWidget()->mapCanvas()){
        c->freeze(true);
        c->stopRendering();
    }
}
bool ApplicationController::exitPending() const{
    return mInterferogramFuture.isRunning()||mUnwrapFuture.isRunning()||
        mRegistrationFuture.isRunning()||mGeoFuture.isRunning();
}
void ApplicationController::shutdown(){
    if(mClosed)return;
    beginExit();
    mClosed=true;
    mInterferogramFuture.waitForFinished();
    mUnwrapFuture.waitForFinished();
    if(mRegistrationFuture.isRunning()){mRegistrationSvc->cancel();mRegistrationFuture.waitForFinished();}
    mGeoFuture.waitForFinished();

    if (mMainWindow && mMainWindow->mapCanvasWidget()) {
        QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
        if (canvas) {
            canvas->stopRendering(); canvas->waitWhileRendering();
            canvas->setLayers(QList<QgsMapLayer*>());
        }
    }

    QgsProject* project = QgsProject::instance();
    if (project) {
        QMap<QString, QgsMapLayer*> layers = project->mapLayers();
        for (auto it = layers.constBegin(); it != layers.constEnd(); ++it)
            project->removeMapLayer(it.key());
    }

    mProductRegistry.clear();
    mPendingProductRegistry.clear();
    SentinelProductManager::instance().clear();

}
