#include "products/ProductDirectory.h"
#include "sensors/NISAR/NisarFiltered.h"
#include "ui/Radar/NisarDisplay.h"
#include "renderers/ProductPresentation.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Map/SarMapMarks.h"
#include <QTreeWidgetItemIterator>
#include <cmath>
#include "app/ProjectManager/ProjectState.h"
#include <QThreadPool>
#include <QAction>
#include "domain/spatial/UtmFootprint.h"
#include <QAbstractButton>
#include "domain/spatial/PixelGrid.h"
#include <qgssinglebandpseudocolorrenderer.h>
#include <qgsrastershader.h>
#include <qgscolorrampshader.h>
#include "ui/Dialogs/Terrain/TerrainMetadataPanel.h"
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include "domain/spatial/CanvasTransform.h"
#include "app/ApplicationController.h"
#include "ui/Map/BackscatterWorkspace.h"
#include "products/Stage.h"
#include "ui/Radar/RadarPreview.h"
#include <QStatusBar>
#include <QLabel>
#include <QScopedValueRollback>
#include <qgscoordinatetransform.h>
#include <qgsrasterdataprovider.h>
#include <qgspalettedrasterrenderer.h>
#include "core/Task/WorkerManager.h"
#include "ui/mainwindow.h"
#include "ui/Map/SpatialControls.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Metadata/SarMetadataPanel.h"

#include "services/Registration/RegistrationServiceImpl.h"
#include "services/Registration/strategy/ProductDetector.h"
#include "services/Interferometry/InterferogramServiceImpl.h"
#include "services/Filtering/FilterServiceImpl.h"
#include "services/Unwrapping/UnwrappingServiceImpl.h"
#include "services/Geocoding/GeocodingServiceImpl.h"

#include "io/SarProductFactory.h"
#include "renderers/RasterRenderer.h"
#include "renderers/Sentinel1RasterProvider.h"
#include "renderers/InSarTiffRasterProvider.h"
#include "sensors/Sentinel1/SentinelZipProduct.h"
#include "io/GeoTIFF/GdalSlcReader.h"
#include "io/QSAR/QsarIO.h"
#include "io/ISarProduct.h"

#include <gdal_priv.h>

#include <qgsrasterlayer.h>
#include <qgslayertree.h>
#include <qgslayertreegroup.h>
#include <qgsproviderregistry.h>

#include <qgsproject.h>
#include <qgsmapcanvas.h>
#include <qgsrectangle.h>
#include <qgscoordinatereferencesystem.h>

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QFileDialog>
#include <QDebug>
#include <QMessageBox>
#include <QMenu>
#include <QAction>
#include <QToolButton>
#include <QApplication>
#include <QtConcurrent/QtConcurrent>
#include <QFutureWatcher>
#include <algorithm>

namespace {
void applyRdStyle(QgsRasterLayer* layer,bool linear){
    auto pol=layer->customProperty("rdPol").toString();
    if(pol.isEmpty())return;
    bool cross=pol=="VH"||pol=="HV";
    double low=cross?-32:-25,high=cross?-5:0;
    double lo=std::pow(10.,low/10),hi=std::pow(10.,high/10);
    auto ramp=new QgsColorRampShader(lo,hi);
    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
    ramp->setClip(false);
    QList<QgsColorRampShader::ColorRampItem> stops;
    for(int i=0;i<256;++i){
        double t=i/255.,db=low+t*(high-low);
        double v=linear?lo+t*(hi-lo):std::pow(10.,db/10);
        stops.append(QgsColorRampShader::ColorRampItem(v,QColor(i,i,i),linear?QString::number(v):QString::number(db,'f',2)+" dB"));
    }
    ramp->setColorRampItemList(stops);
    auto shader=new QgsRasterShader(lo,hi);
    shader->setRasterShaderFunction(ramp);
    auto renderer=new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader);
    if(layer->renderer())renderer->setOpacity(layer->renderer()->opacity());
    layer->setRenderer(renderer);
    layer->triggerRepaint();
}

// "/vsizip/F:/data/x.zip/...SAFE/measurement/iw1-vv.tiff" → sentinel1zip URI
QString toSentinel1Uri(const QString& path)
{
    QString real = path;
    if (real.startsWith("/vsizip/", Qt::CaseInsensitive))
        real = real.mid(8);
    else if (real.startsWith("/vsizip", Qt::CaseInsensitive))
        real = real.mid(7);
    else
        return QString();
    int zipPos = real.indexOf(".zip/", 0, Qt::CaseInsensitive);
    if (zipPos < 0) return QString();
    QString zipPath = real.left(zipPos + 4);
    QString entry = real.mid(zipPos + 5);
    return Sentinel1RasterProvider::buildUri(zipPath, entry);
}

// 本项目输出的复数 GeoTIFF (单波段 CFloat32) → insartiff URI
QString toInSarTiffUri(const QString& path)
{
    GDALDatasetH hDS = GDALOpenEx(path.toUtf8().constData(),
        GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr, nullptr);
    if (!hDS) return QString();
    bool ours = (GDALGetRasterCount(hDS) == 1)
        && (GDALGetRasterDataType(GDALGetRasterBand(hDS, 1)) == GDT_CFloat32);
    GDALClose(hDS);
    return ours ? InSarTiffRasterProvider::buildUri(path) : QString();
}
} // namespace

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
    connect(mMainWindow, &MainWindow::sarProductOpenRequested,
            this, &ApplicationController::onSarProductOpenRequested);
    connect(mMainWindow, &MainWindow::registrationRunRequested,
            this, &ApplicationController::onRegistrationRunRequested);
    connect(mMainWindow, &MainWindow::baselineEstimateRequested,
            this, &ApplicationController::onBaselineEstimateRequested);
    connect(mMainWindow, &MainWindow::interferogramRunRequested,
            this, &ApplicationController::onInterferogramRunRequested);
    connect(mMainWindow,&MainWindow::cancelFilterUnwrap,this,[this](){
        if(!mUnwrapBusy)return;
        mStopUnwrap=true;mPendingFilterPols.clear();
        mFilterSvc->cancel();mUnwrappingSvc->cancel();
    });
    connect(mMainWindow, &MainWindow::filterUnwrapRunRequested,
            this, &ApplicationController::onFilterUnwrapRunRequested);

    ProcessingMonitorPanel* monitor = mMainWindow->processingMonitorPanel();
    connect(mGeocodingSvc.get(),&IProcessingService::progressChanged,monitor,&ProcessingMonitorPanel::onProgress);
    connect(mGeocodingSvc.get(),&IProcessingService::errorOccurred,monitor,&ProcessingMonitorPanel::onError);
    connect(mGeocodingSvc.get(),&IProcessingService::finished,this,[this,monitor](bool ok,QString path){
        if(ok && !mShuttingDown)emit mMainWindow->layerPanel()->layerAddRequested({path});
        monitor->onFinished(ok,path);mGeoBusy=false;
    });
    connect(mWorkerManager, &WorkerManager::taskProgressChanged,
        monitor, &ProcessingMonitorPanel::onProgress);
    connect(mWorkerManager, &WorkerManager::taskFinished,
        monitor, [monitor]() { monitor->onFinished(true, QString()); });
    connect(mWorkerManager, &WorkerManager::taskError,
        monitor, &ProcessingMonitorPanel::onError);

    connect(mRegistrationSvc.get(),&IRegistrationService::orbitSelected,this,[this](QString path,QString summary){
        if(mShuttingDown)return;
        mOrbitSummaries[path]=summary;
        if(mSarPanelPath==path)mMainWindow->sarMetadataPanel()->showOrbit(summary);
    });
    connect(mRegistrationSvc.get(), &IProcessingService::progressChanged,
        monitor, &ProcessingMonitorPanel::onProgress);
    connect(mRegistrationSvc.get(), &IProcessingService::finished, this,
        [this, monitor](bool success, const QString& outputPath) {
            mRegistrationBusy=false;
            if(mShuttingDown)return;
            if (success&&!outputPath.isEmpty()) {
                monitor->appendLog(
                    QStringLiteral("影像配准完成: %1").arg(outputPath), "#4CAF50");
                if (outputPath.endsWith(".qsar", Qt::CaseInsensitive))
                    mProductManager.registerProduct(outputPath);
                emit mMainWindow->layerPanel()->layerAddRequested({outputPath});
            }
            monitor->onFinished(success, outputPath);
        });
    connect(mRegistrationSvc.get(), &IProcessingService::errorOccurred,
        monitor, &ProcessingMonitorPanel::onError);

    connect(mInterferogramSvc.get(), &IProcessingService::progressChanged,
        monitor, &ProcessingMonitorPanel::onProgress);
    connect(mInterferogramSvc.get(), &IProcessingService::finished, this,
        [this, monitor](bool success, const QString& outputPath) {
            if(mShuttingDown)return;
            if (success) {
                monitor->appendLog(QStringLiteral("干涉图生成完成: %1").arg(outputPath), "#4CAF50");
                if (outputPath.endsWith(".qsar", Qt::CaseInsensitive))
                    mProductManager.registerProduct(outputPath);
                // autoLoadToCanvas=false 时只写 QSAR, 由用户手动加载
                if (mInterferogramSvc->params().autoLoadToCanvas)
                    emit mMainWindow->layerPanel()->layerAddRequested({outputPath});
            }
            monitor->onFinished(success, outputPath);
        });
    connect(mInterferogramSvc.get(), &IProcessingService::errorOccurred,
        monitor, &ProcessingMonitorPanel::onError);

    // ── 滤波 → 解缠 链 (Product 驱动) ──
    connect(mFilterSvc.get(), &IProcessingService::progressChanged,
        monitor, &ProcessingMonitorPanel::onProgress);
    connect(mFilterSvc.get(), &IProcessingService::errorOccurred,
        monitor, &ProcessingMonitorPanel::onError);
    connect(mFilterSvc.get(), &IProcessingService::finished, this,
        [this, monitor](bool success, const QString& outputPath) {
            if (success) {
                monitor->appendLog(
                    QStringLiteral("滤波完成: %1").arg(outputPath), "#4CAF50");
                if(mShuttingDown||mStopUnwrap){mUnwrapBusy=false;monitor->onFinished(false,{});return;}
                if(mPendingUnwrapParams.mode==3){
                    emit mMainWindow->layerPanel()->layerAddRequested({outputPath});
                    monitor->onFinished(true,outputPath);runNextFilterUnwrap();return;
                }
                auto& u=mPendingUnwrapParams;
                u.source=outputPath;
                if(!mPendingFilterBase.rifgWindow.isNull()){
                    nisar14::bindFiltered(u,outputPath);
                    u.nisarWindow=QRect(QPoint(),mPendingFilterBase.rifgWindow.size());
                }else u.phasePath=QFileInfo(outputPath).dir().filePath("S1_"+u.polarization+"_ifg_filtered_phase.tif");
                mUnwrappingSvc->setParams(mPendingUnwrapParams);
                mUnwrapFuture=QtConcurrent::run([this]() { mUnwrappingSvc->execute(); });
            } else {
                monitor->appendLog(
                    QStringLiteral("滤波失败，停止解缠"), "#E74C3C");
                mPendingFilterPols.clear();
                mUnwrapBusy=false;
                monitor->onFinished(false,{});
            }
        });
    connect(mUnwrappingSvc.get(), &IProcessingService::progressChanged,
        monitor, &ProcessingMonitorPanel::onProgress);
    connect(mUnwrappingSvc.get(), &IProcessingService::errorOccurred,
        monitor, &ProcessingMonitorPanel::onError);
    connect(mUnwrappingSvc.get(), &IProcessingService::finished, this,
        [this, monitor](bool success, const QString& outputPath) {
            if(success){
                monitor->appendLog(QStringLiteral("解缠完成 %1").arg(outputPath),"#4CAF50");
                if(!mShuttingDown)
                    emit mMainWindow->layerPanel()->layerAddRequested({outputPath});
            }else mPendingFilterPols.clear();
            monitor->onFinished(success, outputPath);
            runNextFilterUnwrap();
        });

    LayerPanel* layerPanel = mMainWindow->layerPanel();
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();

    for(auto a:mMainWindow->findChildren<QAction*>()){
        const auto id=a->objectName();
        if(id=="actOpen"||id=="actLoadWF")connect(a,&QAction::triggered,this,&ApplicationController::openSpatialProject);
        if(id=="actSave"||id=="actSaveWF")connect(a,&QAction::triggered,this,&ApplicationController::saveSpatialProject);
    }
    mProjectButton=spatial::statusControl(mMainWindow,mMainWindow->projectAction());
    mCanvasButton=spatial::statusControl(mMainWindow,mMainWindow->canvasAction());
    mFollowButton=spatial::statusControl(mMainWindow,mMainWindow->followAction());
    for(auto button:{mProjectButton,mCanvasButton,mFollowButton})
        mMainWindow->statusBar()->addPermanentWidget(button);
    auto crsProject=QgsProject::instance();
    if(crsProject->crs().isValid()&&(!crsProject->fileName().isEmpty()||!crsProject->mapLayers().isEmpty()))
        followProject();
    if(!mViewPolicy.initialized&&crsProject->crs().isValid()&&
       canvas->mapSettings().destinationCrs()!=crsProject->crs())
        canvas->setDestinationCrs(crsProject->crs());
    updateCrsLabel();
    connect(crsProject,&QgsProject::crsChanged,this,[this]{
        if(mWritingProject||mShuttingDown)return;
        mViewPolicy.initialized=true;
        if(mViewPolicy.following&&!applyView(spatial::ViewCommand::Follow,QgsProject::instance()->crs()))
            mViewPolicy.following=false;
        updateCrsLabel();
    });
    connect(mMainWindow->mapCanvasWidget(),&MapCanvasWidget::canvasCrsRequested,this,
        [this](const QgsCoordinateReferenceSystem& c){applyView(spatial::ViewCommand::Canvas,c);});
    connect(layerPanel,&LayerPanel::inspectProductUtm,this,[this,canvas](const QString& owner){
        auto layer=QgsProject::instance()->mapLayer(owner);
        if(!layer)return;
        const auto source=layer->crs();
        const auto view=canvas->mapSettings().destinationCrs();
        const auto limits=view.bounds();
        const auto title=tr("UTM 分带与适用范围");
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(layer->source().toUtf8().constData(),GA_ReadOnly)),GDALClose);
        double gt[6];
        if(!ds||!source.isValid()||ds->GetGeoTransform(gt)!=CE_None){
            QMessageBox::warning(mMainWindow,title,tr("无法读取产品原始仿射格网"));return;
        }
        spatial::UtmFootprint footprint;
        const auto ll=QgsCoordinateReferenceSystem::fromEpsgId(4326);
        int outside=0;
        QString problem;
        // Use the outermost sample centers, including shared HGT endpoints.
        for(int i=0;i<=16;++i)for(int j=0;j<=16;++j){
            if(i&&i<16&&j&&j<16&&!(i==8&&j==8))continue;
            double x,y;
            GDALApplyGeoTransform(gt,.5+(ds->GetRasterXSize()-1)*(i/16.),
                                    .5+(ds->GetRasterYSize()-1)*(j/16.),&x,&y);
            const auto point=spatial::displayPoint(source,ll,QgsPointXY(x,y));
            if(!point.ok()||!point.detail.isEmpty()){
                QMessageBox::warning(mMainWindow,title,tr("无法可靠核验产品范围  ")+point.detail);return;
            }
            if(!limits.isNull()&&!spatial::inside(point.point,limits.xMinimum(),limits.yMinimum(),
                                                   limits.xMaximum(),limits.yMaximum()))++outside;
            if(problem.isEmpty()){
                try{footprint.add(point.point.x,point.point.y);}
                catch(const std::runtime_error& e){problem=QString::fromUtf8(e.what());}
            }
        }
        ds.reset();
        int code=0;
        if(problem.isEmpty()){
            try{code=footprint.select();}
            catch(const std::runtime_error& e){problem=QString::fromUtf8(e.what());}
        }
        QString summary=tr("产品 %1   画布 %2\n格网边缘及中心共 65 个检查点\n")
            .arg(source.authid(),view.authid());
        summary+=limits.isNull()?tr("画布适用范围未知"):tr("超出画布适用范围的检查点  %1").arg(outside);
        if(!problem.isEmpty()){
            QMessageBox::information(mMainWindow,title,summary+"\n"+problem);return;
        }
        auto target=QgsCoordinateReferenceSystem::fromEpsgId(code);
        if(!target.isValid()){QMessageBox::warning(mMainWindow,title,tr("缺少目标 EPSG 定义"));return;}
        summary+=tr("\n推荐 WGS 84 / UTM %1%2 · EPSG:%3\n经度范围 %4° 至 %5°，中央经线 %6°\n仅用于显示预检，是否切换独立画布并缩放到产品？")
            .arg(code%100).arg(code>=32700?"S":"N").arg(code).arg(6*(code%100)-186)
            .arg(6*(code%100)-180).arg(6*(code%100)-183);
        QgsRectangle box;
        try{
            QgsCoordinateTransform transform(source,target,QgsProject::instance()->transformContext());
            box=transform.transformBoundingBox(layer->extent());
            if(!transform.isValid()||transform.fallbackOperationOccurred()||!box.isFinite()||box.isEmpty()){
                QMessageBox::warning(mMainWindow,title,tr("目标范围不可用，保留原视图"));return;
            }
        }catch(const QgsCsException&){QMessageBox::warning(mMainWindow,title,tr("目标范围转换失败"));return;}
        QMessageBox prompt(QMessageBox::Question,title,summary,QMessageBox::Yes|QMessageBox::No,mMainWindow);
        prompt.button(QMessageBox::Yes)->setText(tr("切换并缩放"));
        prompt.button(QMessageBox::No)->setText(tr("保持当前画布"));
        prompt.setDefaultButton(QMessageBox::No);
        if(prompt.exec()==QMessageBox::Yes)applyView(spatial::ViewCommand::ZoomProduct,target,&box);
    });
    connect(layerPanel,&LayerPanel::matchProductCrs,this,[this](const QString& owner,bool fit){
        auto layer=QgsProject::instance()->mapLayer(owner);
        if(!layer)return;
        const auto bounds=layer->extent();
        applyView(fit?spatial::ViewCommand::ZoomProduct:spatial::ViewCommand::MatchProduct,
                  layer->crs(),fit?&bounds:nullptr);
    });

    auto tabs=qobject_cast<QTabWidget*>(mMainWindow->centralWidget());
    if(tabs){
        auto dock=new QDockWidget(tr("后向散射与质量"),mMainWindow);
        dock->setObjectName("BackscatterMetadata");dock->setMinimumWidth(360);
        mMainWindow->addDockWidget(Qt::RightDockWidgetArea,dock);
        if(auto sar=mMainWindow->findChild<QDockWidget*>("SarMetadataDock"))mMainWindow->tabifyDockWidget(sar,dock);
        dock->hide();
        mBackscatter=new backscatter::Workspace(layerPanel,tabs,dock);
        mBackscatter->terrainForPlan=[this](grdrd::Request& req){
            req.dem=mMainWindow->processingTerrainPath();
            req.profile=mMainWindow->processingTerrainProfile();
        };
        mBackscatter->showMap=[this,layerPanel,tabs](QString file,QString title){
            auto project=QgsProject::instance();
            auto focus=[&](QgsMapLayer* l){
                tabs->setCurrentIndex(0);
                if(auto node=project->layerTreeRoot()->findLayer(l->id()))node->setItemVisibilityChecked(true);
                rebuildCanvasLayers();
                emit layerPanel->zoomToLayerRequested(l->id());
            };
            for(auto l:project->mapLayers())if(l->customProperty("backscatterPreview").toString()==file){focus(l);return;}
            auto l=new QgsRasterLayer(file,title,"gdal");
            if(!l->isValid()||!l->crs().isValid()){delete l;QMessageBox::warning(mMainWindow,tr("地图预览"),tr("预览图层定位失败"));return;}
            l->setCustomProperty("backscatterPreview",file);
            project->addMapLayer(l);
            layerPanel->onLayerLoaded(l->id(),title,tr("预览"));
            if(!mViewPolicy.initialized)applyView(spatial::ViewCommand::FirstLayer,l->crs());
            mMainWindow->processingMonitorPanel()->appendLog(tr("定位点近似预览，未地形校正，不用于精确测量。"),"#BB6600");
            focus(l);
        };
    }
    connect(layerPanel,&LayerPanel::radarSelected,this,[this,tabs](QString p){
        if(!tabs||mShuttingDown)return;
        radarPreview::open(tabs,{p},[this](QString path){mMainWindow->showPhaseMetadata(path);});
    });
    connect(layerPanel,&LayerPanel::radarActivated,this,[tabs](){if(tabs&&tabs->count()>1&&tabs->widget(1)->objectName()!="backscatterPage")tabs->setCurrentIndex(1);});
    connect(layerPanel,&LayerPanel::radarRemoved,this,[this,tabs](){mMainWindow->clearPhaseMetadata();if(tabs)radarPreview::clear(tabs);});
    mMainWindow->terrainPanel()->applyElevation=[](const QString& id,const terrain::ElevationRamp& style){
        auto layer=qobject_cast<QgsRasterLayer*>(QgsProject::instance()->mapLayer(id));
        if(!layer||!layer->isValid()||!layer->customProperty("isTerrain").toBool()
            ||layer->customProperty("isTerrainQuality").toBool()||style.colors.size()<2||!(style.a<style.b))return false;
        auto ramp=new QgsColorRampShader(style.a,style.b);
        ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
        ramp->setClip(false);
        QList<QgsColorRampShader::ColorRampItem> stops;
        for(int i=0;i<style.colors.size();++i){
            const double z=style.a+(style.b-style.a)*(double(i)/(style.colors.size()-1));
            stops.append(QgsColorRampShader::ColorRampItem(z,style.colors[i],QString::number(z,'g',8)));
        }
        ramp->setColorRampItemList(stops);
        auto shader=new QgsRasterShader(style.a,style.b);
        shader->setRasterShaderFunction(ramp);
        auto renderer=new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader);
        if(layer->renderer())renderer->setOpacity(layer->renderer()->opacity());
        layer->setRenderer(renderer);
        layer->triggerRepaint();
        return true;
    };
    connect(layerPanel,&LayerPanel::layerSelectionChanged,this,[tabs](QString){if(tabs)tabs->setCurrentIndex(0);});
    connect(layerPanel,&LayerPanel::layerVisibilityChanged,this,[tabs](QString,bool on){if(tabs&&on)tabs->setCurrentIndex(0);});
    if(auto action=mMainWindow->findChild<QAction*>("actSarCompare"))
        connect(action,&QAction::triggered,this,[this](){
            if(mSarWindow){mSarWindow->show();mSarWindow->raise();mSarWindow->activateWindow();return;}
            QStringList paths;
            for(auto layer:QgsProject::instance()->mapLayers()){
                if(!qobject_cast<QgsRasterLayer*>(layer)||layer->customProperty("rdPol").toString().isEmpty())continue;
                const auto path=layer->customProperty("phaseReportSource").toString();
                const QFileInfo info(path);
                const auto ext=info.suffix().toLower();
                if((ext=="tif"||ext=="tiff")&&info.isFile())paths<<info.absoluteFilePath();
            }
            paths.removeDuplicates();
            paths.sort(Qt::CaseInsensitive);
            auto workbench=new sar74::Workbench(mMainWindow,paths);
            workbench->setAttribute(Qt::WA_DeleteOnClose);
            mSarWindow=workbench;
            workbench->restore(mSarState);
            auto overlay=new sar74::MapMarks(mMainWindow->mapCanvasWidget()->mapCanvas(),workbench);
            workbench->onChange([workbench,overlay]{overlay->refresh();});
            connect(workbench,&QDialog::finished,this,[this,workbench](int){mSarState=workbench->state();mSarWindow=nullptr;});
            workbench->show();
        });
    if(auto action=mMainWindow->findChild<QAction*>("actRdLinear"))
        connect(action,&QAction::toggled,this,[canvas](bool on){
            for(auto map:QgsProject::instance()->mapLayers())
                if(auto raster=qobject_cast<QgsRasterLayer*>(map))applyRdStyle(raster,on);
            canvas->refresh();
        });
    connect(layerPanel, &LayerPanel::layerAddRequested, this,
        [this, canvas, layerPanel, monitor](const QStringList& files) {
        if (mShuttingDown) return;
        QString groupName = mPendingGroupName;

        QHash<QString,QString> geoReports,manifests;
        QHash<QString,platform7::SarProduct> products;
        QHash<QString,bandStyle::Report> reports;
        // 展开 .qsar 产品文件
        QStringList expandedFiles;QSet<QString> hidden647;QHash<QString,QString> fileGroups;
        const auto originalGroup=groupName;
        for (const QString& f : files) {
            if (f.endsWith(".qsar", Qt::CaseInsensitive)) {
                auto root=stage::read(f);
                if(root["productType"].toString().startsWith("ALOS1_")&&root["radar"].toBool()){
                    QStringList paths;
                    for(auto band:root["bands"].toArray()){
                        auto name=band.toObject()["file"].toString();
                        QFileInfo item(QFileInfo(f).dir(),name);
                        if(name!=item.fileName()||!item.isFile()||item.isSymLink()){paths.clear();break;}
                        paths.append(item.absoluteFilePath());
                    }
                    if(paths.isEmpty())QMessageBox::warning(mMainWindow,"ALOS-1","波段缺失，请保留完整成果目录");
                    else layerPanel->registerRadar(f,paths,true);
                    continue;
                }
                if(root["productType"].toString()=="Terrain" ||
                   (root.isEmpty() && QFileInfo(f).fileName().compare("terrain.qsar",Qt::CaseInsensitive)==0)){
                    const auto path=mMainWindow->terrainPanel()->products.restore(mMainWindow,f);
                    if(path.isEmpty())continue;
                    mMainWindow->terrainPanel()->pendingStyles.insert(QFileInfo(path).canonicalFilePath());
                    bool found=false;
                    for(auto layer:QgsProject::instance()->mapLayers()){
                        auto raster=qobject_cast<QgsRasterLayer*>(layer);
                        if(!raster || QFileInfo(raster->source())!=QFileInfo(path))continue;
                        TerrainProfile settings;
                        if(!TerrainProfile::load(path,settings))continue;
                        raster->setCustomProperty("isTerrain",true);
                        raster->setCustomProperty("terrainKind",settings.kind);
                        layerPanel->focusTerrain(layer->id(),settings.kind);
                        found=true;
                        break;
                    }
                    if(!found && !expandedFiles.contains(path)){
                        manifests.insert(path,f);
                        expandedFiles.append(path);
                        fileGroups.insert(path,QString());
                    }
                    continue;
                }
                if(root["productType"]=="GRDBackscatter"){if(mBackscatter)mBackscatter->open(f);continue;}
                QsarProduct qsar = QsarIO::read(f);
                if(root["radar"].toBool()){
                    QStringList paths;
                    for(const auto& b:qsar.bands)if(b.layerType!="complex")paths<<b.file;
                    layerPanel->registerRadar(f,paths,true);
                    continue;
                }
                if(auto tabs=qobject_cast<QTabWidget*>(mMainWindow->centralWidget()))tabs->setCurrentIndex(0);
                if(qsar.productType=="Interferogram"){
                    QStringList radar;
                    for(const auto& b:qsar.bands)if(!b.ifgFile.isEmpty()){
                        auto dir=QFileInfo(b.file).dir();
                        for(auto suffix:QStringList{"phase","filtered_phase","coh","corr","validity"}){
                            auto path=dir.filePath("S1_"+b.polarization+"_"+suffix+".tif");
                            if(QFileInfo(path).isFile())radar<<path;
                        }
                    }
                    layerPanel->registerRadar(f,radar,false);
                }
                bool maps=qsar.productType=="NISAR_GUNW"||qsar.productType=="GRDTerrainCorrected"||qsar.productType=="ASFDiagnostics"||qsar.productType=="LOSDisplacement"||qsar.productType=="Interferogram"||qsar.productType=="UnwrappedPhase"||qsar.productType=="GeocodedPhase";
                if (!qsar.bands.isEmpty()) {
                    const auto product = platform7::describeProduct(f,root,productdir::origin(f));
                    products.insert(f,product);
                    if(product.type=="LOSDisplacement"||product.type=="GeocodedPhase")
                        reports.insert(f,bandStyle::readReport(f,product.report));
                    // 设置分组名
                    if(qsar.productType=="GRDTerrainCorrected"){
                        const auto base=rdDisplay::shortGroup(root,f);
                        mPendingGroupName=base;
                        for(int n=2;QgsProject::instance()->layerTreeRoot()->findGroup(mPendingGroupName);++n)
                            mPendingGroupName=base+" ("+QString::number(n)+")";
                    }else mPendingGroupName = (qsar.productType=="ASFDiagnostics"?tr("ASF 差异诊断"):qsar.productType=="LOSDisplacement"?tr("LOS 相对位移"):qsar.productType=="Interferogram"?tr("干涉图"):qsar.productType=="GeocodedPhase"?tr("地理编码"):qsar.productType=="UnwrappedPhase"?tr("解缠"):qsar.productType=="RegisteredSLC"?tr("配准"):qsar.productType)
                        +" · "+(maps?QFileInfo(f).dir().dirName():qsar.sourceMaster);
                    if(qsar.productType=="GeocodedPhase"){
                        auto report=product.report.isEmpty()
                            ? stage::read(QFileInfo(f).dir().filePath("geocoded_quality.json"))
                            : reports.value(f).data;
                        auto method=report["method"].toString(root["method"].toString());
                        auto label=method.startsWith("component")?tr("同域双线性"):method=="nearest"?tr("最近邻"):tr("方法未知");
                        mPendingGroupName=tr("地理编码 · ")+label+" · "+QFileInfo(f).dir().dirName();
                    }
                    if(qsar.productType=="NISAR_GUNW"){
                        const QString base=nisarView::group(root)+" · "+productdir::caption(QFileInfo(f).dir());
                        mPendingGroupName=base;
                        for(int n=2;QgsProject::instance()->layerTreeRoot()->findGroup(mPendingGroupName);++n)
                            mPendingGroupName=base+" ("+QString::number(n)+")";
                    }
                    groupName = mPendingGroupName;
                    QgsProject::instance()->layerTreeRoot()->insertGroup(0, groupName);
                    // 检查是否有任何 band 标记为 visible (向后兼容旧 .qsar)
                    bool hasVisible = false;
                    for (const auto& b : qsar.bands)
                        if (b.defaultVisible) { hasVisible = true; break; }
                    auto ordered=qsar.bands;
                    if(qsar.productType=="GRDTerrainCorrected")
                        std::stable_sort(ordered.begin(),ordered.end(),[](const auto &a,const auto &b){
                            return rdDisplay::rank(a.layerType)<rdDisplay::rank(b.layerType);
                        });
                    for (const auto& b : ordered) {
                        if(maps&&(!b.ifgFile.isEmpty()||b.layerType=="complex"))continue;
                        if(qsar.productType=="GeocodedPhase" || qsar.productType=="UnwrappedPhase"){
                            if(!QFileInfo(b.file).fileName().contains("_unw_phase"))hidden647.insert(b.file);
                        }else if(hasVisible&&!b.defaultVisible){
                            if(!maps)continue;
                            hidden647.insert(b.file);
                        }
                        fileGroups.insert(b.file,groupName);
                        manifests.insert(b.file,f);
                        if(qsar.productType=="GeocodedPhase")geoReports.insert(b.file,f);
                        expandedFiles.append(b.file);
                    }
                    monitor->appendLog(
                        QStringLiteral("加载QSAR产品: %1 (%2波段)")
                            .arg(QFileInfo(f).fileName()).arg(qsar.bands.size()),
                        "#4CAF50");
                }
            } else {
                expandedFiles.append(f);
            }
        }

        const bool firstLoad=QgsProject::instance()->mapLayers().isEmpty();
        QList<QgsMapLayer*> newLayers;
        QString firstSar;bool firstSarVV=false,assignedSample=false;
        for (const QString& path : expandedFiles) {
            groupName=fileGroups.value(path,originalGroup);
            QFileInfo fi(path);
            QString name = fi.fileName();
            if (name.isEmpty() || path.startsWith("/vsi"))
                name = path.section('/', -1);

            // /vsizip/ 路径 → 自定义 sentinel1zip Provider (ZIP 内直接渲染)
            // 本项目输出 GeoTIFF → insartiff Provider (幅度渲染+快速采样统计)
            // 转换失败则保持原路径交给 GDAL
            QString uri = path;
            QString providerKey;
            TerrainProfile profile;
            const auto stem=fi.completeBaseName().toLower();
            const auto manifest=manifests.value(path);
            const auto display=products.contains(manifest)
                ? bandStyle::forBand(products.value(manifest),path,reports.value(manifest))
                : name.startsWith("ALOS1_") && name.endsWith("_unwrapped_rad.tif")
                    ? bandStyle::presentation(path) : bandStyle::Presentation{};
            const auto &nisarBand=display.band.nativeFields;
            const bool nisar=display.product.sensor=="NISAR";
            auto rd=rdDisplay::read(path,manifests.value(path));
            const bool configured=QFileInfo(path).isFile() && TerrainProfile::load(path,profile);
            const bool isTerrain=QFileInfo(path).isFile() && !terrain::TerrainProductNode::quality(path) && (configured
                || stem.endsWith("_dem") || stem.endsWith("_dsm") || stem.endsWith("_dtm"));
            if(!configured && stem.endsWith("_dsm"))profile.kind="DSM";
            if(!configured && stem.endsWith("_dtm"))profile.kind="DTM";

            if (path.startsWith("/vsi", Qt::CaseInsensitive)) {
                QString converted = toSentinel1Uri(path);
                if (!converted.isEmpty()) {
                    uri = converted;
                    providerKey = QStringLiteral("sentinel1zip");
                }
            } else {
                QString converted = (nisar||isTerrain||!rd.isEmpty()||stem.startsWith("rd_rgb_")||stem.contains("_los_"))?QString():toInSarTiffUri(path);
                if (!converted.isEmpty()) {
                    uri = converted;
                    providerKey = QStringLiteral("insartiff");
                }
            }

            const bool refMask=display.band.role=="reference"||stem.endsWith("_los_reference");
            QgsRasterLayer* layer = refMask
                ? new QgsRasterLayer(uri,name,"gdal",QgsRasterLayer::LayerOptions(false))
                : providerKey.isEmpty()
                ? new QgsRasterLayer(uri, name)
                : new QgsRasterLayer(uri, name, providerKey);
            if (layer->isValid()) {
                if(rd.value("radiometricFlattening").toBool())
                    layer->setCustomProperty("rtcAlgorithm",rdDisplay::algorithm(rd));
                layer->setCustomProperty("phaseReportSource",path);
                layer->setCustomProperty("projectSource",manifests.value(path,path));
                layer->setCustomProperty("geoManifest",geoReports.value(path));
                layer->setCustomProperty("insar_band_path", uri);
                if(mPendingProductRegistry.contains(path))
                    layer->setCustomProperty("sarSource",mPendingProductRegistry.value(path));
                if (!groupName.isEmpty()) {
                    // SAR 产品: 加到项目+分组
                    QgsProject::instance()->addMapLayer(layer, false);
                    QgsLayerTreeGroup* grp = QgsProject::instance()
                        ->layerTreeRoot()->findGroup(groupName);
                    if (grp) grp->addLayer(layer);  // Match LayerPanel::addChild order.
                    else QgsProject::instance()->layerTreeRoot()->insertLayer(0, layer);
                } else {
                    // 通用栅格: QGIS 自动管理图层树
                    QgsProject::instance()->addMapLayer(layer);
                }
                if(!assignedSample&&!hidden647.contains(path)){canvas->setProperty("sampleId",layer->id());assignedSample=true;}
                newLayers.append(layer);
                if(nisar) layer->setName(nisarView::displayTitle(display));
                if(isTerrain){
                    // Keep the native QGIS raster style independent of elevation metadata.
                    layer->setCustomProperty("isTerrain",true);
                    layer->setCustomProperty("terrainKind",profile.kind);
                }
                else if(rd.value("rtcAux").toBool()&&rdDisplay::rank(rd.value("layerType").toString())<2){
                    const auto type=rd.value("layerType").toString();
                    const auto keys=rdDisplay::legend(type);
                    if(type=="rtcMask"){
                        QgsPalettedRasterRenderer::ClassData palette;
                        for(const auto &key:keys)
                            palette.append(QgsPalettedRasterRenderer::Class(key.value,key.color,key.label));
                        layer->setRenderer(new QgsPalettedRasterRenderer(layer->dataProvider(),1,palette));
                    }else{
                        auto ramp=new QgsColorRampShader(0,180);
                        ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
                        using Stop=QgsColorRampShader::ColorRampItem;
                        QList<Stop> stops;
                        for(const auto &key:keys)stops.append(Stop(key.value,key.color,key.label));
                        ramp->setColorRampItemList(stops);
                        auto shader=new QgsRasterShader(0,180);
                        shader->setRasterShaderFunction(ramp);
                        layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                    }
                }
                else if(!rd.isEmpty()&&!rd["rtcAux"].toBool()){
                    layer->setCustomProperty("rdPol",rd["polarization"].toString());
                    auto action=mMainWindow->findChild<QAction*>("actRdLinear");
                    applyRdStyle(layer,action&&action->isChecked());
                }
                else if(stem=="differencelevel"&&fi.dir().exists("asfdiagnostic.qsar")){
                    auto ramp=new QgsColorRampShader(1,7);
                    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Exact);
                    using Stop=QgsColorRampShader::ColorRampItem;
                    ramp->setColorRampItemList({Stop(1,QColor("#13764e")),Stop(2,QColor("#70ba65")),Stop(3,QColor("#efd349")),Stop(4,QColor("#ef882c")),Stop(5,QColor("#d43136")),Stop(6,QColor("#9033b5")),Stop(7,QColor("#45086d"))});
                    auto shader=new QgsRasterShader(1,7);
                    shader->setRasterShaderFunction(ramp);
                    layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                }
                else if(RasterRenderer::applyProductRenderer(layer,display)){
                    // The selected product supplied its own stretch or class palette.
                }
                else if((display.band.role!="los"||display.style==bandStyle::Style::Los)&&
                        (stem.contains("_los_")||fi.dir().exists("asfdiagnostic.qsar"))&&stem.endsWith("_mm")){
                    double L=display.product.report.isEmpty()
                        ? stage::read(fi.dir().filePath("displacement_quality.json"))["limitMm"].toDouble(10)
                        : display.report["limitMm"].toDouble(10);
                    if(fi.dir().exists("asfdiagnostic.qsar"))L=stem=="difference_mm"?stage::read(fi.dir().filePath("asfdiagnostic_quality.json"))["thresholdMm"].toDouble(2):35;
                    auto ramp=new QgsColorRampShader(-L,L);
                    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
                    using Stop=QgsColorRampShader::ColorRampItem;
                    ramp->setColorRampItemList({Stop(-L,QColor("#2166ac")),Stop(0,Qt::white),Stop(L,QColor("#b2182b"))});
                    auto shader=new QgsRasterShader(-L,L);
                    shader->setRasterShaderFunction(ramp);
                    layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                }
                else if(!refMask) RasterRenderer::applyAutoRenderer(layer, name);
                QString layerType = (rd.isEmpty()||rd["rtcAux"].toBool())?QStringLiteral("Raster"):QStringLiteral("RD");
                if (name.contains("_phase")) layerType = QStringLiteral("相位");
                else if (name.contains("_coh") || name.contains("_corr")) layerType = QStringLiteral("相干性");
                if(isTerrain)layerType=profile.kind;
                if(name.contains("_conncomp"))layerType=tr("连通域");
                else if(name.contains("_interp_reason"))layerType=tr("插值分类");
                else if(name.contains("_interp_delta"))layerType=tr("插值差值");
                else if(name.contains("_reason"))layerType=tr("排除原因");
                else if(name.contains("_mask")||name.contains("_validity"))layerType=tr("掩膜");
                else if(name.contains("_reliability"))layerType=tr("可靠等级");
                if(display.style==bandStyle::Style::Wrapped||display.style==bandStyle::Style::Unwrapped)layerType=tr("相位");
                if(display.style==bandStyle::Style::Coherence)layerType=tr("相干性");
                if(display.style==bandStyle::Style::Components)layerType=tr("连通域");
                if(display.style==bandStyle::Style::Los||(!display.known()&&stem.endsWith("_los_disp_mm")))layerType=tr("LOS 位移 (mm)");
                if(display.band.role=="mask")layerType=tr("掩膜");
                if(display.band.role=="reason")layerType=tr("排除原因");
                if(display.band.role=="reliability")layerType=tr("可靠等级");
                if(stem.endsWith("_los_minus_asf_mm"))layerType=tr("本地 − ASF (mm)");
                if(stem.endsWith("_los_reference"))layerType=tr("参考像元");
                if(stem.endsWith("_los_cycle_candidates"))layerType=tr("疑似整周跳变");
                if(stem.endsWith("_los_atmosphere_corrected_mm"))layerType=tr("大气改正 LOS (mm)");
                auto classes=radarPreview::legend(name);
                if(!display.known()&&(refMask||(!groupName.isEmpty()&&name.startsWith("S1_")))&&!classes.isEmpty()&&
                   !name.contains("_conncomp")&&!name.contains("_components")&&!isTerrain){
                    QgsPalettedRasterRenderer::ClassData palette;
                    for(auto item:classes.split("  ",Qt::SkipEmptyParts)){
                        int code=item.left(1).toInt();
                        palette.append(QgsPalettedRasterRenderer::Class(code,radarPreview::color(code),item));
                    }
                    layer->setRenderer(new QgsPalettedRasterRenderer(layer->dataProvider(),1,palette));
                }
                const auto owner=layer->customProperty("sarSource").toString();
                const auto src=mProductRegistry.constFind(owner);
                const auto sar=src==mProductRegistry.constEnd()?SarProductModel{}:src->snapshot();
                const auto descriptor=sar.find(path);
                bool visible=!hidden647.contains(path);
                if(descriptor&&sar.sentinel()&&firstSarVV)
                    visible=descriptor->polarization=="VV";
                if(!visible)if(auto node=QgsProject::instance()->layerTreeRoot()->findLayer(layer->id()))
                    node->setItemVisibilityChecked(false);
                QString displayName=name;
                if(nisar){displayName=nisarView::displayTitle(display);layerType=nisarBand["unit"].toString();}
                if(!rd.isEmpty())displayName=rdDisplay::shortBand(rd);
 if(fi.dir().exists("asfdiagnostic.qsar")){
 QMap<QString,QString> titles={{"difference_mm","本地 − ASF (mm)"},{"pairedlocal_mm","共同基准本地 (mm)"},{"pairedasf_mm","共同基准 ASF (mm)"},{"patchid","异常斑块编号"},{"differencelevel","绝对差等级"},{"candidatecycle","疑似整周异常"}};
 displayName=titles.value(stem,name);layerType=stem.startsWith("paired")?"配对":stem.endsWith("_mm")?"差值":stem=="differencelevel"?"分级":"异常";}
                if(descriptor){
                    layerPanel->addSarBand(layer->id(),sar,path,visible);
                    if(firstSar.isEmpty()){firstSar=layer->id();firstSarVV=descriptor->polarization=="VV";}
                }else layerPanel->onLayerLoaded(layer->id(), displayName,
                    layerType, groupName,visible);
                if(!rd.isEmpty()){
                    if(auto tree=layerPanel->findChild<QTreeWidget*>()){
                        for(QTreeWidgetItemIterator it(tree);*it;++it){
                            if((*it)->data(0,Qt::UserRole).toString()!=layer->id())continue;
                            (*it)->setToolTip(1,rdDisplay::title(rd.value("layerType").toString())+"\n"+path);
                            if(auto parent=(*it)->parent()){
                                if(manifests.contains(path))parent->setToolTip(1,groupName+"\n"+manifests.value(path));
                            }
                            break;
                        }
                    }
                }
                if(isTerrain)layerPanel->focusTerrain(layer->id(),profile.kind);
                qDebug() << "[InSAR] Layer loaded:" << name;
            } else {
                layerPanel->onLayerError(QStringLiteral("无法加载: %1").arg(name));
                delete layer;
            }
        }

        bool initial=false;
        if(!mViewPolicy.initialized){
            for(auto layer:newLayers){
                if(!layer->crs().isValid())continue;
                if(applyView(spatial::ViewCommand::FirstLayer,layer->crs())){
                    initial=true;break;
                }
            }
        }
        rebuildCanvasLayers();
        QSet<QString> reported;
        const auto dest=canvas->mapSettings().destinationCrs();
        const auto bounds=dest.bounds();
        for(auto layer:newLayers){
            const auto path=layer->customProperty("phaseReportSource").toString();
            const auto product=geoReports.value(path);
            if(!product.isEmpty()){
                if(reported.contains(product))continue;
                reported.insert(product);
                mMainWindow->showOutputGrid(product,stage::read(QFileInfo(product).dir().filePath("geocoded_quality.json")));
            }
            if((product.isEmpty()&&!layer->customProperty("isTerrain").toBool())||
               !dest.isValid()||bounds.isNull()||!layer->crs().isValid()||layer->crs()==dest)continue;
            const auto ll=spatial::displayPoint(layer->crs(),QgsCoordinateReferenceSystem::fromEpsgId(4326),layer->extent().center());
            if(!ll.ok()||!spatial::inside(ll.point,bounds.xMinimum(),bounds.yMinimum(),bounds.xMaximum(),bounds.yMaximum()))
                monitor->appendLog(tr("%1（%2）%3。画布 %4 保持不变，建议通过状态栏选择产品坐标系。")
                    .arg(layer->name(),layer->crs().authid(),ll.ok()?tr("中心超出画布投影适用范围，显示可能变形"):tr("中心坐标无法核验"),dest.authid()),"#BB6600");
        }
        updateCrsLabel();
        if(initial || (!newLayers.isEmpty() && (firstLoad||canvas->extent().isEmpty())))canvas->zoomToFullExtent();
        for(auto layer:newLayers){
            auto path=layer->customProperty("phaseReportSource").toString();
            if(!hidden647.contains(path)&&mMainWindow->showPhaseMetadata(path,layer->customProperty("projectSource").toString())){
                layerPanel->activateMap(layer->id());
 if(QFileInfo(path).dir().exists("asfdiagnostic.qsar")&&mMainWindow->openAsf)mMainWindow->openAsf(QFileInfo(path).absolutePath());
 break;
            }
        }
        if(!firstSar.isEmpty())layerPanel->activateMap(firstSar);
        mPendingGroupName.clear();
        if (mPendingLoadCount > 0) --mPendingLoadCount;
    });

    connect(layerPanel, &LayerPanel::layerOrderChanged, this, [this]() {
        if (!mShuttingDown) rebuildCanvasLayers();
    });

    connect(layerPanel, &LayerPanel::layerVisibilityChanged, this,
        [this](const QString& id, bool visible) {
        QgsLayerTreeLayer* node = QgsProject::instance()->layerTreeRoot()->findLayer(id);
        if (node) {
            node->setItemVisibilityChecked(visible);
        } else {
            QgsMapLayer* layer = QgsProject::instance()->mapLayer(id);
            if (layer) {
                QgsProject::instance()->layerTreeRoot()->insertLayer(0, layer);
                qWarning() << "[Layer] 图层在注册表但不在树中, 已恢复:" << layer->name();
            }
        }
        rebuildCanvasLayers();
    });

    connect(layerPanel, &LayerPanel::layerRemoveRequested, this,
        [this, layerPanel](const QStringList& ids) {
        QgsLayerTreeGroup* root = QgsProject::instance()->layerTreeRoot();
        for (const QString& id : ids) {
            QgsLayerTreeLayer* node = root->findLayer(id);
            QgsLayerTreeNode* parent = node ? node->parent() : nullptr;
            auto panel=mMainWindow->terrainPanel();
            if(id==mProbeId){mProbe.reset();mProbeId.clear();}
            panel->forgetLayer(id);
            if(panel->layerId==id){panel->display({},{},{},{});mMainWindow->setActiveTerrain({});}
            QgsProject::instance()->removeMapLayer(id);
            layerPanel->onLayerRemoved(id);  // 同步移除 QTreeWidget 项
            if (parent && parent != root && parent->children().isEmpty()) {
                QgsLayerTreeNode* gp = parent->parent();
                if (gp) static_cast<QgsLayerTreeGroup*>(gp)->removeChildNode(parent);
            }
        }
        rebuildCanvasLayers();
        auto view=mMainWindow->mapCanvasWidget()->mapCanvas();
        if(!QgsProject::instance()->mapLayer(view->property("sampleId").toString())){
            mMainWindow->clearPhaseMetadata();displaySar({});
        }
    });

    connect(layerPanel, &LayerPanel::fullExtentRequested, this,
        [canvas]() {
            canvas->zoomToFullExtent();
        });

    connect(layerPanel, &LayerPanel::zoomToLayerRequested, this,
        [this,canvas](const QString& id) {
        QgsMapLayer* layer = QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        auto target=canvas->mapSettings().destinationCrs();
        if(!layer->crs().isValid() || !target.isValid()){
            mMainWindow->processingMonitorPanel()->onError(QStringLiteral("缺少坐标系，无法缩放至图层"));return;
        }
        try {
            QgsCoordinateTransform tr(layer->crs(),target,QgsProject::instance());
            auto box=tr.transformBoundingBox(layer->extent());
            if(!box.isEmpty() && box.isFinite()){canvas->setExtent(box);canvas->refresh();}
        }catch(const QgsCsException&){mMainWindow->processingMonitorPanel()->onError(QStringLiteral("图层范围转换失败"));}
    });

    connect(layerPanel,&LayerPanel::configureElevation,this,[this](const QString& id){
        auto layer=QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        mMainWindow->editTerrainHeight(layer->source());
    });
    connect(layerPanel,&LayerPanel::exportElevation,this,[this](const QString& id){
        if(auto layer=QgsProject::instance()->mapLayer(id))mMainWindow->exportTerrainHeight(layer->source());
    });
    connect(canvas,&QgsMapCanvas::xyCoordinates,this,[this,canvas](const QgsPointXY& p){
        if(mShuttingDown)return;
        auto mapCrs=canvas->mapSettings().destinationCrs();
        QString msg=mapCrs.authid()+"  "+p.toString(5);
        auto lyr=qobject_cast<QgsRasterLayer*>(QgsProject::instance()->mapLayer(canvas->property("sampleId").toString()));
        auto ll=spatial::displayPoint(mapCrs,QgsCoordinateReferenceSystem("EPSG:4326"),p);
        if(!ll.detail.isEmpty())msg+="  "+ll.detail;
        if(ll.ok()){
            msg+=tr("   经度 / 纬度 ")+QgsPointXY(ll.point.x,ll.point.y).toString(6);
            if(lyr&&lyr->isValid()&&!lyr->extent().isEmpty()){
                auto local=spatial::displayPoint(mapCrs,lyr->crs(),p,&ll.point);
                if(!local.detail.isEmpty()&&local.detail!=ll.detail)msg+="  "+local.detail;
                if(!local.ok()){mMainWindow->statusBar()->showMessage(msg,1200);return;}
                const QgsPointXY q(local.point.x,local.point.y);
                const QString source=lyr->source();
                if(mProbeId!=lyr->id()||mProbeSource!=source){
                    mProbe.reset();mProbeId=lyr->id();mProbeSource=source;
                    if(lyr->providerType()=="gdal"&&QFileInfo(source).isFile()){
                        auto candidate=std::make_unique<spatial::PixelProbe>();
                        if(candidate->open(source))mProbe=std::move(candidate);
                    }
                }
                bool numeric=false;
                if(mProbe){
                    const auto pixel=mProbe->read(q.x(),q.y());
                    if(pixel.state!=spatial::SampleState::Outside){
                        numeric=pixel.state==spatial::SampleState::Valid;
                        const QString value=numeric?QString::number(pixel.value,'g',10):
                            (pixel.state==spatial::SampleState::Missing?tr("NoData"):tr("读取失败"));
                        msg+=tr("   行 %1  列 %2   波段1 %3   %4")
                             .arg(pixel.row+1).arg(pixel.col+1).arg(value,lyr->name());
                    }
                }else if(lyr->extent().contains(q)&&lyr->dataProvider()){
                    // A provider may expose a warped or GCP preview without a native affine grid.
                    bool ok=false;
                    const auto val=lyr->dataProvider()->sample(q,1,&ok);
                    numeric=ok&&std::isfinite(val);
                    msg+=tr("   显示采样 %1 · 原始行列不可用   %2")
                         .arg(numeric?QString::number(val,'g',10):QStringLiteral("NoData"),lyr->name());
                }
                if(numeric&&((source.contains("_los_")&&source.endsWith("_mm.tif"))||QFileInfo(source).fileName()=="los_mm.tif"))msg+=" mm";
            }
        }
        mMainWindow->statusBar()->showMessage(msg,1200);
    });
    connect(layerPanel,&LayerPanel::layerSelectionChanged,this,[this,canvas](const QString& id){
        if(id!=mProbeId){mProbe.reset();mProbeId.clear();}
        canvas->setProperty("sampleId",id);
        mMainWindow->clearPhaseMetadata();
        if(id.isEmpty()){displaySar({});return;}
        if(auto current=QgsProject::instance()->mapLayer(id)){
            auto path=current->customProperty("geoManifest").toString();
            if(!path.isEmpty()){
                auto root=stage::read(path);
                auto report=stage::read(QFileInfo(path).dir().filePath("geocoded_quality.json"));
                mMainWindow->showOutputGrid(path,report.isEmpty()?root:report);
            }
        }
        auto layer=QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        const QString owner=layer->customProperty("terrainOwner").toString();
        const QString selectedBand=owner.isEmpty()?QString():layer->name();
        if(!owner.isEmpty()){
            layer=QgsProject::instance()->mapLayer(owner);
            if(!layer)return;
        }
        if(layer->customProperty("isTerrain").toBool()){
            const auto mainId=layer->id();
            auto path=layer->source();
            TerrainProfile profile;terrain::Raster input;
            if(!TerrainProfile::load(path,profile))profile.kind=layer->customProperty("terrainKind","DEM").toString();
            if(input.open(path)){
                const auto info=terrain::TerrainReaderFactory::identify(path,input.m);
                const auto caption=terrain::TerrainReaderFactory::shortName(path,info,profile.userProduct);
                mMainWindow->setActiveTerrain(path,caption);
                auto panel=mMainWindow->layerPanel();
                if(panel->canAttachTerrain(mainId)){
                    terrain::TerrainProductNode product;
                    product.id=mainId;product.path=path;product.caption=caption;product.kind=profile.kind;
                    product.discover(info,input.m);
                    QVariantMap qualityPaths;
                    for(auto& band:product.bands){
                        auto aux=new QgsRasterLayer(band.uri,band.label,"gdal",QgsRasterLayer::LayerOptions(false));
                        if(!aux->isValid()){delete aux;product.issues<<band.path;continue;}
                        if(band.cache)QObject::connect(aux,&QObject::destroyed,[keep=band.cache](){Q_UNUSED(keep);});
                        aux->setCustomProperty("terrainOwner",mainId);
                        aux->setCustomProperty("terrainAsset",band.path);
                        band.id=aux->id();
                        qualityPaths.insert(band.label,band.path);
                        auto project=QgsProject::instance();
                        project->addMapLayer(aux,false);
                        auto node=project->layerTreeRoot()->insertLayer(0,aux);
                        node->setItemVisibilityChecked(false);
                    }
                    layer->setCustomProperty("terrainQualityPaths",qualityPaths);
                    layer->setCustomProperty("terrainIssues",product.issues.join("\n"));
                    panel->attachTerrainProduct(product);
                }
                panel->setTerrainCaption(mainId,caption,path);
                QMap<QString,QString> bands;
                const auto paths=layer->customProperty("terrainQualityPaths").toMap();
                for(auto it=paths.cbegin();it!=paths.cend();++it)bands.insert(it.key(),it.value().toString());
                mMainWindow->terrainPanel()->display(mainId,path,input.m,profile,&info,selectedBand,layer->customProperty("terrainIssues").toString(),bands);
            }else{
                mMainWindow->setActiveTerrain({});
                mMainWindow->terrainPanel()->display({},{},{},{});
            }
            mMainWindow->showTerrainTab(true);
            return;
        }
        if(mMainWindow->showPhaseMetadata(layer->customProperty("phaseReportSource").toString(),layer->customProperty("projectSource").toString()))return;
        displaySar(layer->customProperty("sarSource").toString(),layer->customProperty("phaseReportSource").toString());
    });
}

void ApplicationController::displaySar(const QString& path,QString raster,bool reload){
    mSarPanelPath=path;
    auto it=mProductRegistry.constFind(path);
    mMainWindow->showTerrainTab(false);
    auto panel=mMainWindow->sarMetadataPanel();
    if(it==mProductRegistry.constEnd()){panel->clearMetadata();return;}
    panel->display(it->snapshot(),raster,mOrbitSummaries.value(path),reload);
}

void ApplicationController::geocodeRadar(const QString& path,bool smooth){
    if(mGeoBusy || path.isEmpty())return;
    mGeoBusy=true;GeocodingParams p;p.radarPhase=path;if(smooth)p.phaseSampling=GeocodingParams::PhaseSampling::ComponentBilinear;mGeocodingSvc->setParams(p);
    mGeoFuture=QtConcurrent::run([this](){mGeocodingSvc->execute();});
}

void ApplicationController::loadTerrain(const QString& path){
    if(terrain::TerrainProductNode::quality(path))return;
    TerrainProfile profile;
    if(!TerrainProfile::load(path,profile))return;
    mMainWindow->setActiveTerrain(path);
    bool found=false;
    for(auto layer:QgsProject::instance()->mapLayers()){
        auto raster=qobject_cast<QgsRasterLayer*>(layer);
        if(!raster || QFileInfo(raster->source())!=QFileInfo(path))continue;
        raster->setCustomProperty("isTerrain",true);
        raster->setCustomProperty("terrainKind",profile.kind);
        found=true;
        mMainWindow->layerPanel()->focusTerrain(layer->id(),profile.kind);
    }
    if(!found)emit mMainWindow->layerPanel()->layerAddRequested({path});

}

namespace {
bool horizontalView(const QgsCoordinateReferenceSystem& c){
    return c.isValid()&&(c.type()==Qgis::CrsType::Geographic2d||c.type()==Qgis::CrsType::Projected);
}
QString viewName(const QgsCoordinateReferenceSystem& c){
    if(!c.isValid())return QStringLiteral("未设置");
    return c.authid().isEmpty()?c.description():c.authid();
}
}
void ApplicationController::updateCrsLabel(){
    auto canvas=mMainWindow->mapCanvasWidget()->mapCanvas();
    const auto project=QgsProject::instance()->crs();
    const auto dest=canvas->mapSettings().destinationCrs();
    mProjectButton->setText(tr("工程 %1 ▾").arg(viewName(project)));
    mCanvasButton->setText(tr("画布 %1 ▾").arg(viewName(dest)));
    mProjectButton->setToolTip(tr("设置工程坐标系\n")+project.description());
    mCanvasButton->setToolTip(tr("独立设置画布坐标系\n")+dest.description());
    mFollowButton->setText(mViewPolicy.following?tr("跟随工程"):tr("独立 · 恢复跟随"));
    mFollowButton->setEnabled(!mViewPolicy.following&&project.isValid());
}
void ApplicationController::setProjectEpsg(int epsg){
    applyView(spatial::ViewCommand::Project,QgsCoordinateReferenceSystem::fromEpsgId(epsg));
}
void ApplicationController::setCanvasEpsg(int epsg){
    applyView(spatial::ViewCommand::Canvas,QgsCoordinateReferenceSystem::fromEpsgId(epsg));
}
void ApplicationController::followProject(){
    applyView(spatial::ViewCommand::Follow,QgsProject::instance()->crs());
}
bool ApplicationController::applyView(spatial::ViewCommand cmd,const QgsCoordinateReferenceSystem& crs,
                                      const QgsRectangle* fit){
    auto project=QgsProject::instance();
    auto canvas=mMainWindow->mapCanvasWidget()->mapCanvas();
    auto plan=mViewPolicy.plan(cmd);
    auto fail=[this](QString why){
        mMainWindow->processingMonitorPanel()->onError(why);
        mMainWindow->statusBar()->showMessage(why,5000);
        return false;
    };
    if(!horizontalView(crs))return fail(tr("请选择有效的二维地理或投影坐标系"));
    if(plan.fit&&(!fit||fit->isEmpty()||!fit->isFinite()))return fail(tr("产品范围无效，已保留原视图"));
    const auto old=canvas->mapSettings().destinationCrs();
    const auto box=canvas->extent();
    const auto scale=canvas->scale();
    const bool switchView=plan.canvas&&old!=crs;
    const bool preserve=switchView&&!plan.fit&&cmd!=spatial::ViewCommand::FirstLayer&&
        old.isValid()&&!box.isEmpty()&&!canvas->layers().isEmpty();
    QgsPointXY center;
    QString warning;
    if(preserve){
        if(!box.isFinite()||!std::isfinite(scale)||scale<=0)return fail(tr("当前视图范围或比例尺无效"));
        auto ll=spatial::displayPoint(old,QgsCoordinateReferenceSystem::fromEpsgId(4326),canvas->center());
        if(!ll.ok())return fail(ll.detail);
        auto dest=spatial::displayPoint(old,crs,canvas->center(),&ll.point);
        if(!dest.ok())return fail(dest.detail);
        center=QgsPointXY(dest.point.x,dest.point.y);
        warning=dest.detail.isEmpty()?ll.detail:dest.detail;
    }
    if(switchView||plan.fit){
        auto restore=[&]{
            if(old.isValid())canvas->setDestinationCrs(old);
            if(box.isFinite()&&!box.isEmpty())canvas->setExtent(box);
            canvas->refresh();
        };
        try{
            if(switchView)canvas->setDestinationCrs(crs);
            if(plan.fit)canvas->setExtent(*fit);
            else if(preserve){canvas->setCenter(center);canvas->zoomScale(scale);}
            if(canvas->mapSettings().destinationCrs()!=crs||
               ((plan.fit||preserve)&&(!canvas->extent().isFinite()||canvas->extent().isEmpty()))){
                restore();return fail(tr("无法建立目标视图，已尝试恢复"));
            }
        }catch(const QgsCsException&){
            restore();return fail(tr("投影切换失败，已尝试恢复"));
        }
        if(switchView)canvas->clearExtentHistory();
        canvas->refresh();
    }
    mViewPolicy.commit(plan);
    if(plan.project&&project->crs()!=crs){
        QScopedValueRollback<bool> changing(mWritingProject,true);
        project->setCrs(crs);
    }
    updateCrsLabel();
    if(!warning.isEmpty()){
        mMainWindow->processingMonitorPanel()->appendLog(warning,"#BB6600");
        mMainWindow->statusBar()->showMessage(warning,6000);
    }
    return true;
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

// ──────────────────────────────────────────────────────────
// 产品菜单
// ──────────────────────────────────────────────────────────
QMenu* ApplicationController::buildProductMenu(bool isMaster)
{
    QMenu* menu = new QMenu(mMainWindow);

    QAction* openAct = menu->addAction(QStringLiteral("📂 打开产品文件..."));
    connect(openAct, &QAction::triggered, this, [this, isMaster]() {
        QString path = QFileDialog::getOpenFileName(mMainWindow,
            QStringLiteral("选择 Sentinel-1 产品"), QString(),
            QStringLiteral("Sentinel-1 产品 (*.zip *.SAFE);;所有文件 (*.*)"));
        if (!path.isEmpty()) {
            mPendingAutoSelect = isMaster ? 1 : 0;
            onSarProductOpenRequested(path);
        }
    });

    if (!mProductRegistry.isEmpty()) {
        menu->addSeparator();
        for (auto it = mProductRegistry.constBegin(); it != mProductRegistry.constEnd(); ++it) {
            const QString& path = it.key();
            const ProductSourceInfo& info = it.value();
            QString label = QStringLiteral("%1 [%2bands] Orbit%3")
                .arg(info.displayName)
                .arg(info.bands.size())
                .arg(info.sensorInfo.relativeOrbit);
            QAction* act = menu->addAction(label);
            if (isMaster) {
                connect(act, &QAction::triggered, this, [this, path]() {
                    onMasterProductSelected(path); });
            } else {
                connect(act, &QAction::triggered, this, [this, path]() {
                    onSlaveProductSelected(path); });
            }
        }
    }
    return menu;
}

void ApplicationController::onMasterProductSelected(const QString& productPath)
{
    auto it = mProductRegistry.find(productPath);
    if (it == mProductRegistry.end()) return;
    mSelectedMasterPath = productPath;
    const ProductSourceInfo& info = it.value();

    RegistrationParams& rp = mMainWindow->regParams();
    rp.masterProductPath = info.productPath;
    rp.masterDisplayName = info.displayName;
    rp.masterPath = info.productPath;
    rp.masterOrbitVectors = info.orbitVectors;
    rp.masterDoppler = info.doppler;
    rp.masterRangeSpacing = info.sensorInfo.rangeSpacing;
    rp.masterAzimuthSpacing = info.sensorInfo.azimuthSpacing;
    rp.masterNearRange = info.sensorInfo.nearRange;
    rp.masterPrf = info.sensorInfo.prf;
    rp.wavelength = info.sensorInfo.wavelength;
    // 产品模式 (UI 策略页显示用; 运行时以服务内 ProductDetector 检测为准)
    int burstCount = info.bands.isEmpty() ? 0 : info.bands.first().burstCount;
    rp.productMode = ProductDetector::detect(info.sensorInfo, burstCount);

    mMainWindow->updateImageSelectionLabel(mMainWindow->masterInfoLabel(), info.displayName);
    qDebug() << "[Reg] Master product:" << info.displayName;

    // 配对数检查
    if (!mSelectedSlavePath.isEmpty()) {
        auto sit = mProductRegistry.find(mSelectedSlavePath);
        if (sit != mProductRegistry.end()) {
            mMainWindow->updateImageSelectionLabel(
                mMainWindow->slaveInfoLabel(),
                QStringLiteral("%1 (%2对)")
                    .arg(sit->displayName)
                    .arg(std::min(info.bands.size(), sit->bands.size())));
        }
    }

    ProcessingMonitorPanel* m = mMainWindow->processingMonitorPanel();
    if (m) m->appendLog(QStringLiteral("主产品: %1 Orbit%2 %3波段")
        .arg(info.displayName).arg(info.sensorInfo.relativeOrbit)
        .arg(info.bands.size()), "#4A90D9");
}

void ApplicationController::onSlaveProductSelected(const QString& productPath)
{
    auto it = mProductRegistry.find(productPath);
    if (it == mProductRegistry.end()) return;
    mSelectedSlavePath = productPath;
    const ProductSourceInfo& info = it.value();

    RegistrationParams& rp = mMainWindow->regParams();
    rp.slaveProductPath = info.productPath;
    rp.slaveDisplayName = info.displayName;
    rp.slavePath = info.productPath;
    rp.slaveOrbitVectors = info.orbitVectors;
    rp.slaveDoppler = info.doppler;
    rp.wavelength = info.sensorInfo.wavelength;

    // 配对信息
    int pairs = 0;
    if (!mSelectedMasterPath.isEmpty()) {
        auto mit = mProductRegistry.find(mSelectedMasterPath);
        if (mit != mProductRegistry.end())
            pairs = std::min(mit->bands.size(), info.bands.size());
    }

    QString infoText = info.displayName;
    if (pairs > 0) infoText += QStringLiteral(" (%1对)").arg(pairs);
    mMainWindow->updateImageSelectionLabel(mMainWindow->slaveInfoLabel(), infoText);
    qDebug() << "[Reg] Slave product:" << info.displayName;

    ProcessingMonitorPanel* m = mMainWindow->processingMonitorPanel();
    if (m) {
        m->appendLog(QStringLiteral("辅产品: %1 Orbit%2 %3波段")
            .arg(info.displayName).arg(info.sensorInfo.relativeOrbit)
            .arg(info.bands.size()), "#4A90D9");

        if (!mSelectedMasterPath.isEmpty()) {
            auto mit = mProductRegistry.find(mSelectedMasterPath);
            if (mit != mProductRegistry.end()) {
                if (info.sensorInfo.relativeOrbit != mit->sensorInfo.relativeOrbit)
                    m->appendLog(QStringLiteral("⚠ 轨道号不同 (%1 vs %2)!")
                        .arg(mit->sensorInfo.relativeOrbit)
                        .arg(info.sensorInfo.relativeOrbit), "#E67E22");
                else
                    m->appendLog(QStringLiteral("✓ 轨道号一致, 可配准 %1 对波段").arg(pairs), "#4CAF50");
            }
        }
    }
}

// ──────────────────────────────────────────────────────────
// 配准执行 / 基线估算
// ──────────────────────────────────────────────────────────
void ApplicationController::onRegistrationRunRequested(const RegistrationParams& params)
{
    if(mShuttingDown||mRegistrationBusy||mRegistrationSvc->isRunning())return;
    auto run=params;
    if(run.demPath.isEmpty())run.demPath=qEnvironmentVariable("INSAR_TERRAIN_DEM");
    if(!run.baselineOnly && !run.demPath.isEmpty() && !terrain::configure(mMainWindow,run.demPath,run.terrainProfile,true))return;
    if(!run.baselineOnly&&!run.demPath.isEmpty())mMainWindow->terrainPanel()->refreshProfile(run.demPath);
    mRegistrationBusy=true;
    for(const auto& path:{run.masterProductPath,run.slaveProductPath}){
        mOrbitSummaries.remove(path);
        if(mSarPanelPath==path)mMainWindow->sarMetadataPanel()->showOrbit({});
    }
    mRegistrationSvc->setParams(run);
    // SentinelDataReader 已绕过 GDAL VSI, 与画布 GeoTIFF 转换无 VSI 冲突
    // 直接启动配准, 无需等待 mPendingLoadCount
    mRegistrationFuture=QtConcurrent::run([this]() {
        mRegistrationSvc->execute();
    });
}

void ApplicationController::onInterferogramRunRequested(const InterferogramParams& params)
{
    if (mInterferogramFuture.isRunning()||mInterferogramSvc->isRunning()) {
        mMainWindow->processingMonitorPanel()->appendLog(QStringLiteral("干涉图正在生成，请等待当前任务完成"), "#E53935");
        return;
    }
    auto run=params;
    if(!run.demPath.isEmpty() && !terrain::configure(mMainWindow,run.demPath,run.terrainProfile,true))return;
    if(!run.demPath.isEmpty())mMainWindow->terrainPanel()->refreshProfile(run.demPath);
    mInterferogramSvc->setParams(run);
    mInterferogramFuture=QtConcurrent::run([this]() { mInterferogramSvc->execute(); });
}

void ApplicationController::onFilterUnwrapRunRequested(const FilterUnwrapParams& params)
{
    if(mUnwrapBusy){
        mMainWindow->processingMonitorPanel()->appendLog(QStringLiteral("解缠正在运行"),"#E53935");
        return;
    }
    if(!mProductManager.registerProduct(params.inputProductId)){
        mMainWindow->processingMonitorPanel()->onError(QStringLiteral("无法读取干涉产品"));
        return;
    }
    InterferogramProduct prod = mProductManager.interferogram(params.inputProductId);

    if(prod.raw().productType!="Interferogram"&&prod.raw().productType!="FilteredPhase"&&prod.raw().productType!="NISAR_RIFG"){
        mMainWindow->processingMonitorPanel()->onError(tr("请选择干涉或滤波产品"));return;
    }
    if(prod.raw().productType=="FilteredPhase"&&params.unwrap.mode!=1){
        mMainWindow->processingMonitorPanel()->onError(tr("独立滤波产品请选择雷达 · 已滤波"));return;
    }
    // 极化解析 (Product 驱动): 用户指定单极化, 否则处理产品全部极化
    QStringList pols;
    if (params.filter.polarization.isEmpty()) {
        pols = prod.polarizations();
    } else {
        if (prod.mergedBand(params.filter.polarization))
            pols << params.filter.polarization;
    }
    if (pols.isEmpty()) {
        mMainWindow->processingMonitorPanel()->appendLog(
            QStringLiteral("产品无可处理的极化波段"), "#E53935");
        return;
    }

    mUnwrapBusy=true;mStopUnwrap=false;
    mPendingFilterBase = params.filter;
    mPendingFilterBase.inputProductId = params.inputProductId;
    mPendingFilterBase.coherenceThreshold=params.unwrap.coherenceThreshold;
    mPendingFilterPols = pols;
    mPendingUnwrapParams = params.unwrap;
    runNextFilterUnwrap();
}

void ApplicationController::runNextFilterUnwrap()
{
    if(mPendingFilterPols.isEmpty() || mShuttingDown){mUnwrapBusy=false;return;}
    FilterParams fp=mPendingFilterBase;
    fp.polarization=mPendingFilterPols.takeFirst();
    const auto product=mProductManager.interferogram(fp.inputProductId);
    auto& p=mPendingUnwrapParams;
    p.polarization=fp.polarization;
    if(p.outputDir.isEmpty())p.outputDir=QFileInfo(fp.inputProductId).absolutePath()+"/unwrap";
    p.radarLookup.clear();
    if(!p.mapGrid){
        const auto file=QFileInfo(fp.inputProductId).dir().filePath("geocoded/S1_"+fp.polarization+"_radar_index.tif");
        if(QFileInfo(file).isFile())p.radarLookup=file;
    }
    p.phasePath.clear();p.coherencePath.clear();p.concentrationPath.clear();
    for(const auto& b:product.raw().bands){
        if(b.polarization!=p.polarization || b.ifgFile.isEmpty()!=p.mapGrid)continue;
        if(b.layerType=="phase")p.phasePath=b.file;
        if(b.layerType=="coherence")p.coherencePath=b.file;
        if(b.layerType=="phase_concentration")p.concentrationPath=b.file;
    }
    p.source=fp.inputProductId;
    const QString prefix=QFileInfo(p.source).absolutePath()+(p.mapGrid?"/geocoded/S1_":"/radar/S1_")+p.polarization;
    p.validity=prefix+"_validity.tif";
    if(!p.mapGrid&&!QFileInfo(p.validity).isFile())p.validity.clear();
    if(p.mode==1)p.phasePath=prefix+"_filtered_phase.tif";
    p.filterHistory=p.mode<2?QStringLiteral("复用已有滤波相位"):
        QStringLiteral("Goldstein α=%1 FFT=%2").arg(fp.goldsteinAlpha).arg(fp.goldsteinWindowSize);
    if(p.mapGrid){
        const auto rows=stage::read(QFileInfo(p.source).dir().filePath("ifg_geometry.json"))["products"].toArray();
        for(const auto& entry:rows){
            auto rec=entry.toObject();
            if(rec["polarization"].toString()==p.polarization&&rec["filter"].toString()=="none")
                p.filterHistory=tr("复用未滤波地图相位");
        }
    }
    fp.outputDir=p.outputDir;fp.saveComplex=p.mode==3||p.diagnostics;
    if(product.raw().productType=="NISAR_RIFG"){
        if(fp.rifgWindow.isEmpty()||p.mode<2||(p.mode==2&&!p.snaphu)||!p.maskPath.isEmpty()){
            mMainWindow->processingMonitorPanel()->onError(tr("RIFG 请使用雷达选区、SNAPHU 或仅滤波，并清空外部掩膜"));
            mUnwrapBusy=false;return;
        }
        p.radarLookup.clear();p.validity.clear();
        p.filterHistory=(fp.rifgAmplitude?QStringLiteral("NISAR RIFG · 原始振幅 · "):QStringLiteral("NISAR RIFG · exp(iφ) · "))+p.filterHistory;
        mMainWindow->processingMonitorPanel()->appendLog(p.filterHistory,"#4A90D9");
        mFilterSvc->setParams(fp);
        mUnwrapFuture=QtConcurrent::run([this](){mFilterSvc->execute();});
        return;
    }
    if(product.raw().productType=="FilteredPhase"&&!nisar14::info(p.source).isEmpty()){
        if(!p.snaphu||p.nisarWindow.isEmpty()||!p.maskPath.isEmpty()){
            mMainWindow->processingMonitorPanel()->onError(tr("NISAR 已滤波产品需要雷达选区和 SNAPHU，请清空外部掩膜"));
            mUnwrapBusy=false;return;
        }
        nisar14::bindFiltered(p,fp.inputProductId);
        p.filterHistory=tr("NISAR RIFG · 复用滤波相位");
    }else if(product.raw().productType=="FilteredPhase"){
        QDir dir=QFileInfo(p.source).dir();
        QString base=dir.filePath("S1_"+p.polarization+"_");
        p.phasePath=base+"ifg_filtered_phase.tif";p.coherencePath=base+"coh.tif";
        p.concentrationPath=base+"corr.tif";
        p.validity=QFileInfo(base+"validity.tif").isFile()?base+"validity.tif":QString();
        p.radarLookup=provenance::resolve(dir,stage::read(dir.filePath("filtered_quality.json")),"radarLookup");
    }
    auto monitor646=mMainWindow->processingMonitorPanel();
    monitor646->appendLog(p.polarization+" "+p.filterHistory,"#4A90D9");
    if((p.mode!=3&&(p.coherencePath.isEmpty()||(!p.snaphu&&p.concentrationPath.isEmpty())))||
       (p.mode<2?!QFileInfo(p.phasePath).isFile():product.complexIfg(p.polarization).isEmpty())){
        auto monitor=mMainWindow->processingMonitorPanel();
        monitor->onError(QStringLiteral("缺少相位、复数干涉图或质量栅格。旧雷达产品请选重新滤波"));
        mPendingFilterPols.clear();mUnwrapBusy=false;monitor->onFinished(false,{});return;
    }
    if(p.mode<2){
        mUnwrappingSvc->setParams(p);
        mUnwrapFuture=QtConcurrent::run([this](){mUnwrappingSvc->execute();});
    }else{
        fp.complexPath=product.complexIfg(p.polarization);
        mFilterSvc->setParams(fp);
        mUnwrapFuture=QtConcurrent::run([this](){mFilterSvc->execute();});
    }
}

void ApplicationController::onBaselineEstimateRequested()
{
    RegistrationParams p = mMainWindow->collectRegParams();
    p.estimateBaseline = true;
    p.baselineOnly = true;
    onRegistrationRunRequested(p);
}

// ──────────────────────────────────────────────────────────
// SAR 产品打开
// ──────────────────────────────────────────────────────────
void ApplicationController::onSarProductOpenRequested(const QString& path)
{
    if (mShuttingDown) return;

    if(mProductRegistry.contains(path)){
        auto project=QgsProject::instance();
        for(auto id:mMainWindow->layerPanel()->orderedLayerIds()){
            auto existing=project->mapLayer(id);
            if(!existing||existing->customProperty("sarSource").toString()!=path)continue;
            mMainWindow->layerPanel()->activateMap(id);
            if(mPendingAutoSelect==1)onMasterProductSelected(path);
            else if(mPendingAutoSelect==0)onSlaveProductSelected(path);
            mPendingAutoSelect=-1;
            return;
        }
    }
    qDebug() << "[Controller] onSarProductOpenRequested called with:" << path;

    ProcessingMonitorPanel* monitor = mMainWindow->processingMonitorPanel();
    if (monitor)
        monitor->appendLog(QStringLiteral("正在加载产品..."), "#4A90D9");
    QApplication::processEvents(); // 刷新 UI

    QScopedPointer<ISarProduct> product(createSarProduct(path));
    if (!product || !product->open(path)) {
        QMessageBox::warning(mMainWindow, QStringLiteral("打开失败"),
            QStringLiteral("无法识别该 Sentinel-1 产品。"));
        return;
    }
    qDebug() << "[Controller] product opened OK, bands:" << product->bands().size();

    SarSensorInfo sensorInfo = product->sensorInfo();
    QList<OrbitStateVector> orbitVectors = product->orbitStateVectors();
    DopplerInfo doppler = product->dopplerCentroid();

    // 构建 ProductSourceInfo
    ProductSourceInfo prodInfo;
    prodInfo.productPath = path;
    prodInfo.bands = product->bands();
    prodInfo.sensorInfo = sensorInfo;
    prodInfo.orbitVectors = orbitVectors;
    prodInfo.doppler = doppler;
    prodInfo.annotation = product->annotation();
    prodInfo.annotationsBySwath = product->allAnnotations();
    QString shortDate = sensorInfo.acquisitionStart.toString("MMdd");
    prodInfo.displayName = QStringLiteral("%1_%2 Orbit%3")
        .arg(sensorInfo.missionId.isEmpty() ? sensorInfo.sensorType : sensorInfo.missionId)
        .arg(shortDate)
        .arg(sensorInfo.relativeOrbit);
    mProductRegistry[path] = prodInfo;

    qDebug() << "========== [Registration Data] Product Loaded ==========";
    qDebug() << "  Display Name:" << prodInfo.displayName;
    qDebug() << "  wavelength     =" << sensorInfo.wavelength << "m";
    qDebug() << "  incidenceAngle =" << sensorInfo.incidenceAngleMid << "deg";
    qDebug() << "  nearRange      =" << sensorInfo.nearRange << "m";
    qDebug() << "  rangeSpacing   =" << sensorInfo.rangeSpacing << "m";
    qDebug() << "  azimuthSpacing =" << sensorInfo.azimuthSpacing << "m";
    qDebug() << "  prf            =" << sensorInfo.prf << "Hz";
    qDebug() << "==========================================================";

    const auto& bands = prodInfo.bands;

    // 图层
    LayerPanel* layerPanel = mMainWindow->layerPanel();
    if (layerPanel && !bands.isEmpty()) {
        mPendingGroupName=prodInfo.snapshot().caption()+" · "+sensorInfo.acquisitionStart.toString("hhmmss");
        while(QgsProject::instance()->layerTreeRoot()->findGroup(mPendingGroupName))mPendingGroupName+=" +";
        mSarPanelPath.clear();
        mMainWindow->sarMetadataPanel()->clearMetadata();
        QgsProject::instance()->layerTreeRoot()->insertGroup(0, mPendingGroupName);

        QStringList paths;
        for (const auto& b : bands) {
            paths.append(b.rasterPath);
            mPendingProductRegistry[b.rasterPath] = path;
        }
        if(prodInfo.snapshot().sentinel()){
            QStringList preferred,others;
            for(const auto& b:bands)(b.polarization=="VV"?preferred:others).append(b.rasterPath);
            paths=preferred+others;
        }
        emit layerPanel->layerAddRequested(paths);
        for(const auto& f:paths)mPendingProductRegistry.remove(f);
    }else displaySar(path,{},true);

    // 监控面板
    if (monitor) {
        QStringList bandInfo;
        for (const auto& b : bands)
            bandInfo.append(QStringLiteral("  %1 %2 %3×%4")
                .arg(b.polarization).arg(b.subSwath)
                .arg(b.rasterSize.width()).arg(b.rasterSize.height()));
        monitor->appendLog(QStringLiteral("已加载: %1\n波段:\n%2")
            .arg(prodInfo.displayName).arg(bandInfo.join("\n")), "#4CAF50");
    }

    // 自动选择
    if (mPendingAutoSelect == 1) {
        onMasterProductSelected(path); mPendingAutoSelect = -1;
    } else if (mPendingAutoSelect == 0) {
        onSlaveProductSelected(path); mPendingAutoSelect = -1;
    }
}

void ApplicationController::rebuildCanvasLayers()
{
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
    if (!canvas) return;

    QgsLayerTree* root = QgsProject::instance()->layerTreeRoot();
    QList<QgsMapLayer*> visible;
    // QgsMapCanvas draws the first layer on top. Preserve the panel order
    // across product groups, individual bands and visibility changes.
    QStringList ids = mMainWindow->layerPanel()->orderedLayerIds();
    for (const QString& id : root->findLayerIds())
        if (!ids.contains(id)) ids.append(id);  // Unmanaged project layers
    for (const QString& id : ids) {
        QgsLayerTreeLayer* node = root->findLayer(id);
        if (node && node->isVisible()) {
            QgsMapLayer* layer = node->layer();
            if (layer) visible.append(layer);
        }
    }
    QStringList order;
    for(auto layer:visible)if(!layer->customProperty("sarSource").toString().isEmpty())
        order<<layer->customProperty("phaseReportSource").toString();
    if(auto panel=mMainWindow->sarMetadataPanel())panel->setCanvasOrder(order);
    canvas->setLayers(visible);
    canvas->refresh();

    // 自动选择已在 onSarProductOpenRequested 中处理，此处不再重复

    if (mMainWindow->masterButton() && !mProductRegistry.isEmpty())
        mMainWindow->masterButton()->setMenu(buildProductMenu(true));
    if (mMainWindow->slaveButton() && !mProductRegistry.isEmpty())
        mMainWindow->slaveButton()->setMenu(buildProductMenu(false));
}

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

void ApplicationController::saveSpatialProject(){
    if(mShuttingDown)return;
    auto c=mMainWindow->mapCanvasWidget()->mapCanvas();
    auto project=QgsProject::instance();
    auto path=QFileDialog::getSaveFileName(mMainWindow,tr("保存空间工程"),{},tr("空间工程 (*.insarproj)"));
    if(path.isEmpty())return;
    if(!path.endsWith(".insarproj",Qt::CaseInsensitive)){
        path+=".insarproj";
        if(QFileInfo::exists(path)&&QMessageBox::question(mMainWindow,tr("保存工程"),tr("覆盖已有空间工程？"))!=QMessageBox::Yes)return;
    }
    try{
        spatial::ProjectState s;
        auto encode=[](const QgsCoordinateReferenceSystem& crs){
            return crs.authid().startsWith("EPSG:")?crs.authid():crs.toWkt();
        };
        if(mBackscatter)s.backscatterRefs=mBackscatter->save(QFileInfo(path).absoluteDir());
        s.project=encode(project->crs());
        s.canvas=encode(c->mapSettings().destinationCrs());
        s.following=mViewPolicy.following;
        s.x=c->center().x();s.y=c->center().y();s.scale=c->scale();
        for(auto node:project->layerTreeRoot()->findLayers()){
            auto layer=node->layer();
            if(!layer||layer->customProperty("isTerrainQuality").toBool()||layer->customProperty("backscatterPreview").isValid())continue;
            auto f=layer->customProperty("projectSource",layer->source()).toString();
            if(layer->customProperty("isTerrain").toBool()){
                auto product=mMainWindow->terrainPanel()->products.find(layer->source());
                if(product&&QFileInfo(product->manifest).isFile())f=product->manifest;
            }
            if(QFileInfo(f).isFile()&&!s.files.contains(f))s.files.prepend(QFileInfo(f).absoluteFilePath());
        }
        if(!s.backscatterRefs.isEmpty()&&s.files.isEmpty()&&!mViewPolicy.initialized){s.project.clear();s.canvas.clear();}
        s.sarAnalysis=mSarWindow?mSarWindow->state():mSarState;
        s.save(path);
        mMainWindow->statusBar()->showMessage(tr("空间工程已保存，引用 %1 个文件").arg(s.files.size()+s.backscatterRefs.size()),5000);
    }catch(const std::exception& e){QMessageBox::warning(mMainWindow,tr("保存失败"),QString::fromUtf8(e.what()));}
}
void ApplicationController::openSpatialProject(){
    if(mShuttingDown)return;
    auto path=QFileDialog::getOpenFileName(mMainWindow,tr("打开空间工程"),{},tr("空间工程 (*.insarproj)"));
    if(path.isEmpty())return;
    try{
        auto s=spatial::ProjectState::read(path);
        auto decode=[](const QString& text){
            return text.startsWith("EPSG:")?QgsCoordinateReferenceSystem::fromEpsgId(text.mid(5).toInt()):
                QgsCoordinateReferenceSystem::fromWkt(text);
        };
        auto p=decode(s.project),v=decode(s.canvas);
        bool onlyRadar=!s.backscatterRefs.isEmpty()&&s.project.isEmpty();
        spatial::ProjectState::require(onlyRadar||(horizontalView(p)&&horizontalView(v)));
        if(QMessageBox::question(mMainWindow,tr("恢复空间工程"),
            tr("将恢复工程和画布坐标系，保留现有图层并合并 %1 个文件引用。请仅打开可信工程。继续？").arg(s.files.size()+s.backscatterRefs.size()),
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        if(onlyRadar){
            if(mBackscatter)mBackscatter->restore(QFileInfo(path).absoluteDir(),s.backscatterRefs);
            return;
        }
        if(!applyView(spatial::ViewCommand::Canvas,v)||!applyView(spatial::ViewCommand::Project,p))return;
        if(s.following&&!applyView(spatial::ViewCommand::Follow,p))return;
        if(!s.sarAnalysis.isEmpty()){
            mSarState=s.sarAnalysis;
            if(mSarWindow)mSarWindow->restore(mSarState);
        }
        QSet<QString> loaded;
        for(auto l:QgsProject::instance()->mapLayers())
            loaded.insert(QFileInfo(l->customProperty("projectSource",l->source()).toString()).canonicalFilePath());
        for(auto f:s.files){
            QFileInfo info(f);
            if(!info.isFile()){
                mMainWindow->processingMonitorPanel()->appendLog(tr("工程引用缺失：%1").arg(f),"#BB6600");
                continue;
            }
            if(loaded.contains(info.canonicalFilePath()))continue;
            emit mMainWindow->layerPanel()->layerAddRequested({f});
            loaded.insert(info.canonicalFilePath());
        }
        auto c=mMainWindow->mapCanvasWidget()->mapCanvas();
        if(mBackscatter)mBackscatter->restore(QFileInfo(path).absoluteDir(),s.backscatterRefs);
        c->setCenter(QgsPointXY(s.x,s.y));c->zoomScale(s.scale);c->refresh();
        updateCrsLabel();
    }catch(const std::exception& e){QMessageBox::warning(mMainWindow,tr("打开失败"),QString::fromUtf8(e.what()));}
}
