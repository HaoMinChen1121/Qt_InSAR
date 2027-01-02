#include "io/Terrain/TerrainProfileStore.h"
#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QTabWidget>
#include <qgsmapcanvas.h>
#include "ui/Ribbon/IconManager.h"
#include "app/ApplicationController.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Dialogs/Terrain/TerrainMetadataPanel.h"
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include "ui/Dialogs/Terrain/VerticalExportDialog.h"
#include "ui/Dialogs/Terrain/VerticalQuality.h"
#include "ui/Dialogs/Terrain/TerrainDirectory.h"
#include "ui/Dialogs/Terrain/TerrainCatalogDialog.h"

void MainWindow::createCategoryTerrain(SARibbonCategory* terrainPage)
{
    auto terrainPanel = terrainPage->addPanel(QStringLiteral("高程产品"));
    auto managementPanel = terrainPage->addPanel(tr("产品管理"));
    auto directoryPanel = terrainPage->addPanel(tr("数据目录"));
    auto projection = terrainPage->addPanel(tr("空间参考"));
    auto geometryPanel = terrainPage->addPanel(tr("SAR 几何"));
    auto openTerrain = createAction(tr("自动识别"), ":/icon/icon/folder-stats.svg", "actTerrainOpen");
    openTerrain->setToolTip(tr("导入或重新设置单个 DEM / DSM / DTM"));
    terrainPanel->addLargeAction(openTerrain);
    connect(openTerrain, &QAction::triggered, this, [this]() {
        auto path = QFileDialog::getOpenFileName(
            this, tr("打开或重新配置高程产品"), {},
            tr("地形栅格 (*.tif *.tiff *.vrt *.hgt *.hgt.zip NASADEM_HGT_*.zip *.img *.asc);;所有文件 (*)"));
        path = terrain::importHgtIfNeeded(this, path);
        TerrainProfile p;
        if (!terrain::configure(this, path, p, false))
            return;
        setActiveTerrain(path);
        if (mAppController)
            mAppController->loadTerrain(path);
    });
    auto scanTerrain = [this](const QString& key) {
        auto dir = QFileDialog::getExistingDirectory(this, tr("选择地形产品目录"));
        if (dir.isEmpty() || !mAppController)
            return;
        terrain::TerrainDirectory dialog(this, dir, key);
        if (dialog.exec() != QDialog::Accepted)
            return;
        const auto files = dialog.selected();
        for (const auto& file : files) {
            auto path = terrain::importHgtIfNeeded(this, file, key);
            if (!path.isEmpty() && terrain::prepareSelection(this, path, key))
                mAppController->loadTerrain(path);
        }
    };
    auto professional = terrain::professionalButton(
        this, IconManager::icon("terrain/building", openTerrain->icon()),
        [this, scanTerrain](terrain::ProductEntry entry) {
            if (!entry.format.isEmpty()) {
                scanTerrain(entry.key);
                return;
            }
            auto path = QFileDialog::getOpenFileName(this, entry.label, {}, tr("高程产品 (*.*)"));
            path = terrain::importHgtIfNeeded(this, path, entry.key);
            if (path.isEmpty() || !mAppController)
                return;
            terrain::Raster input;
            if (!input.open(path)) {
                QMessageBox::warning(this, entry.label, tr("无法读取单波段高程栅格，请检查文件格式及坐标系。"));
                return;
            }
            QString choice;
            if (!terrain::confirmProduct(this, entry, terrain::TerrainReaderFactory::identify(path, input.m),
                                         input.m, choice))
                return;
            TerrainProfile profile;
            if (terrain::configure(this, path, profile, false, false, choice))
                mAppController->loadTerrain(path);
        });
    terrainPanel->addLargeWidget(professional);
    auto folderAction = createAction(tr("打开地形目录"), ":/icon/icon/folder-stats.svg", "actTerrainDirectory");
    directoryPanel->addLargeAction(folderAction);
    auto catalogAction = createAction(tr("地形目录索引"), ":/icon/icon/folder-table.svg", "actTerrainCatalog");
    directoryPanel->addLargeAction(catalogAction);
    connect(catalogAction, &QAction::triggered, this, [this] {
        terrain::TerrainCatalogDialog dialog(this);
        if (dialog.exec() != QDialog::Accepted || !mAppController)
            return;
        for (const auto& file : dialog.paths) {
            auto path = terrain::importHgtIfNeeded(this, file);
            if (!path.isEmpty() && terrain::prepareSelection(this, path))
                mAppController->loadTerrain(path);
        }
    });
    auto geoidAction = createAction(tr("格网资源库"), ":/icon/icon/folder-stats.svg", "actGeoidLibrary");
    directoryPanel->addLargeAction(geoidAction);
    auto quality = terrainPage->addPanel(tr("垂直转换质检"));
    auto editHeight = createAction(tr("高程设置"), ":/icon/icon/folder-table.svg", "actEditTerrainHeight");
    auto convertHeight = createAction(tr("高程转换与输出"), ":/icon/icon/save.svg", "actExportTerrainHeight");
    quality->addSmallAction(editHeight);
    quality->addSmallAction(convertHeight);
    connect(editHeight, &QAction::triggered, this, [this] { editTerrainHeight(mTerrainPath); });
    connect(convertHeight, &QAction::triggered, this, [this] { exportTerrainHeight(mTerrainPath); });
    mVerticalPoint = createAction(tr("高程查询"), ":/icon/icon/folder-table.svg", "actVerticalPoint");
    mVerticalPoint->setCheckable(true);
    mVerticalPoint->setToolTip("点击地图查询当前地形，右键或 Esc 取消");
    auto audit = createAction(tr("高程质量检查"), ":/icon/icon/folder-stats.svg", "actVerticalAudit");
    quality->addLargeAction(mVerticalPoint);
    quality->addLargeAction(audit);
    connect(mVerticalPoint, &QAction::triggered, this, [this](bool checked) {
        if (!checked)
            return;
        if (mTerrainPath.isEmpty()) {
            mVerticalPoint->setChecked(false);
            QMessageBox::information(this, "高程查询", "请先选中地形产品。");
            return;
        }
        if (auto tabs = qobject_cast<QTabWidget*>(centralWidget()))
            tabs->setCurrentIndex(0);
        mMapCanvasWidget->mapCanvas()->setFocus();
        mMonitorPanel->appendLog("左键点击地图查询当前地形，右键或 Esc 取消。", "#4A90D9");
    });
    connect(audit, &QAction::triggered, this, [this] {
        mVerticalPoint->setChecked(false);
        runVerticalQuality(true);
    });
    connect(geoidAction, &QAction::triggered, this, [this] {
        terrain::GeoidLibrary library(this);
        library.exec();
    });
    connect(folderAction, &QAction::triggered, this, [scanTerrain] { scanTerrain({}); });
    mTerrainLabel = new QLabel(tr("未指定地形"), this);
    mTerrainLabel->setTextFormat(Qt::PlainText);
    mTerrainLabel->setFixedWidth(mTerrainLabel->fontMetrics().horizontalAdvance("NASADEM · N19W156") + 24);
    geometryPanel->addSmallWidget(mTerrainLabel);
    auto manageTerrain = createAction(tr("地形产品列表"), ":/icon/icon/layout.svg", "actManageTerrain");
    managementPanel->addSmallAction(manageTerrain);
    connect(manageTerrain, &QAction::triggered, this, [this] {
        auto path = mTerrainPanel->chooseTerrain(this);
        if (path.isEmpty() || !mAppController)
            return;
        if (!QFileInfo(path).isFile()) {
            QMessageBox::warning(this, tr("地形"), tr("找不到所选栅格"));
            return;
        }
        TerrainProfile profile;
        if (!terrain::ProfileStore::load(path, profile) && !terrain::configure(this, path, profile, false))
            return;
        mAppController->loadTerrain(path);
    });
    auto openManifest =
        createAction(tr("打开地形产品"), ":/icon/icon/folder-stats.svg", "actOpenTerrainProduct");
    managementPanel->addSmallAction(openManifest);
    connect(openManifest, &QAction::triggered, this, [this] {
        auto file = QFileDialog::getOpenFileName(this, tr("打开地形清单"), {}, tr("地形产品 (terrain.qsar)"));
        if (!file.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({file});
    });
    auto saveManifest = createAction(tr("另存地形产品"), ":/icon/icon/save.svg", "actSaveTerrainProduct");
    managementPanel->addSmallAction(saveManifest);
    connect(saveManifest, &QAction::triggered, this, [this] {
        const auto path = mTerrainPath;
        if (path.isEmpty()) {
            QMessageBox::information(this, tr("地形"), tr("请先选中高程图层"));
            return;
        }
        if (mTerrainPanel->products.saveAs(this, path, mTerrainPanel->displayFor(path)) && mAppController)
            mAppController->loadTerrain(path);
    });
    auto useTerrain = createAction(tr("设为处理地形"), ":/icon/icon/save.svg", "actTerrainUse");
    useTerrain->setToolTip(tr("关联配准与干涉任务；地理编码沿用父产品定位表"));
    geometryPanel->addSmallAction(useTerrain);
    connect(useTerrain, &QAction::triggered, this, [this]() {
        const auto path = mTerrainPath;
        TerrainProfile p;
        if (path.isEmpty()) {
            QMessageBox::information(this, tr("地形"), tr("请先导入地形产品"));
            return;
        }
        if (!terrain::configure(this, path, p, true))
            return;
        mRegParams.demPath = path;
        mIfgParams.demPath = path;
        mRegParams.terrainProfile = p;
        mIfgParams.terrainProfile = p;
        if (!mTerrainPanel->refreshProfile(path))
            mMonitorPanel->appendLog(tr("高程配置已保存，当前面板未刷新，请重新选择该产品"), "#BB6600");
        mMonitorPanel->appendLog(tr("已关联高程文件，干涉阶段沿用所选参考相位模式  ") + path, "#4A90D9");
    });

    addSpatialActions(projection);
}

void MainWindow::setActiveTerrain(const QString& path, const QString& caption)
{
    mTerrainPath = path;
    const auto title = caption.isEmpty() ? QFileInfo(path).completeBaseName() : caption;
    mTerrainLabel->setText(path.isEmpty() ? tr("未指定地形")
                                          : mTerrainLabel->fontMetrics().elidedText(
                                                title, Qt::ElideMiddle, mTerrainLabel->width() - 4));
    mTerrainLabel->setToolTip(path.isEmpty() ? QString() : title + "\n" + path);
}

void MainWindow::editTerrainHeight(QString path)
{
    if (path.isEmpty()) {
        QMessageBox::information(this, "高程设置", "请先选择地形产品。");
        return;
    }
    TerrainProfile p;
    if (!terrain::configure(this, path, p, false))
        return;
    auto sync = [&](auto& task) {
        if (!task.demPath.isEmpty() && QFileInfo(task.demPath) == QFileInfo(path)) {
            task.terrainProfile = p;
            if (!p.ready()) {
                task.demPath.clear();
                mMonitorPanel->appendLog("高程配置仅供显示，已解除任务的处理地形关联。", "#BB6600");
            }
        }
    };
    sync(mRegParams);
    sync(mIfgParams);
    if (mAppController)
        mAppController->loadTerrain(path);
    mTerrainPanel->refreshProfile(path);
}
void MainWindow::exportTerrainHeight(QString path)
{
    mVerticalPoint->setChecked(false);
    auto output = terrain::showVerticalExport(this, path);
    if (!output.isEmpty() && mAppController)
        mAppController->loadTerrain(output);
}

void MainWindow::runVerticalQuality(bool batch, double lon, double lat)
{
    const auto file = mTerrainPath;
    TerrainProfile p;
    if (file.isEmpty()) {
        QMessageBox::information(this, "垂直转换质检", "请先选中地形产品。");
        return;
    }
    if (!terrain::ProfileStore::load(file, p) || !p.ready()) {
        QMessageBox::information(this, "垂直转换质检", "请先核实高程基准、单位及格网并保存高程设置。");
        return;
    }
    terrain::showVerticalQuality(this, file, p, batch, lon, lat);
}
