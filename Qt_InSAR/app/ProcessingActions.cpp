#include "products/ProductDirectory.h"
#include "sensors/NISAR/NisarFiltered.h"
#include <QThreadPool>
#include <QAction>
#include "ui/Dialogs/Terrain/TerrainMetadataPanel.h"
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include "domain/spatial/CanvasTransform.h"
#include "app/ApplicationController.h"
#include "products/Stage.h"
#include <QStatusBar>
#include <QLabel>
#include <qgscoordinatetransform.h>
#include <qgsrasterdataprovider.h>
#include "core/Task/WorkerManager.h"
#include "ui/mainwindow.h"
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
#include "sensors/Sentinel1/SentinelZipProduct.h"
#include "io/QSAR/QsarIO.h"
#include <gdal_priv.h>
#include <qgsrasterlayer.h>
#include <qgslayertree.h>
#include <qgslayertreegroup.h>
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
#include <QToolButton>
#include <QApplication>
#include <QtConcurrent/QtConcurrent>
#include <QFutureWatcher>
#include <algorithm>

void ApplicationController::connectProcessing()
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
}

void ApplicationController::geocodeRadar(const QString& path,bool smooth){
    if(mGeoBusy || path.isEmpty())return;
    mGeoBusy=true;GeocodingParams p;p.radarPhase=path;if(smooth)p.phaseSampling=GeocodingParams::PhaseSampling::ComponentBilinear;mGeocodingSvc->setParams(p);
    mGeoFuture=QtConcurrent::run([this](){mGeocodingSvc->execute();});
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
