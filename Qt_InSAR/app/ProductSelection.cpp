#include <QAction>
#include "domain/spatial/CanvasTransform.h"
#include "app/ApplicationController.h"
#include <QStatusBar>
#include <QLabel>
#include <qgscoordinatetransform.h>
#include <qgsrasterdataprovider.h>
#include "ui/mainwindow.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Metadata/SarMetadataPanel.h"
#include "services/Registration/strategy/ProductDetector.h"
#include "io/SarProductFactory.h"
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
