#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QFileDialog>
#include "ui/Layers/LayerPanel.h"
#include "ui/Map/RdRgb.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Map/GrdWorkbench.h"

void MainWindow::createCategoryPreprocessing(SARibbonCategory* grdPage)
{
    auto grdPanel = grdPage->addPanel(tr("Sentinel-1 GRD"));
    auto calibrate = createAction(tr("GRD 辐射定标"), ":/icon/icon/folder-table.svg", "actGrdCalibration");
    auto viewGrd = createAction(tr("打开后向散射"), ":/icon/icon/folder-stats.svg", "actGrdView");
    grdPanel->addLargeAction(calibrate);
    grdPanel->addLargeAction(viewGrd);
    auto rdPanel = grdPage->addPanel(tr("RD 地形校正"));
    auto rdOpen = createAction(tr("打开 RD 成果"), ":/icon/icon/folder-table.svg", "actRdOpen");
    auto rdLinear = createAction(tr("RD 线性显示"), ":/icon/icon/folder-stats.svg", "actRdLinear");
    rdLinear->setObjectName("actRdLinear");
    rdLinear->setCheckable(true);
    rdLinear->setToolTip(tr("勾选后所有 RD 功率图层按线性值显示，取消后恢复 dB 拉伸"));
    auto rdRgb = createAction(tr("RD 双极化 RGB"), ":/icon/icon/folder-stats.svg", "actRdRgb");
    rdPanel->addLargeAction(rdOpen);
    rdPanel->addLargeAction(rdLinear);
    rdPanel->addLargeAction(rdRgb);
    auto compareSar = createAction(tr("SAR 成果对比"), ":/icon/icon/folder-stats.svg", "actSarCompare");
    compareSar->setObjectName("actSarCompare");
    rdPanel->addLargeAction(compareSar);
    connect(rdOpen, &QAction::triggered, this, [this] {
        auto path = QFileDialog::getOpenFileName(
            this, tr("打开地形校正成果"), {}, tr("地形校正 (terrain_corrected.qsar RD_*.tif);;QSAR (*.qsar)"));
        if (!path.isEmpty())
            emit mLayerPanel->layerAddRequested({path});
    });
    connect(rdRgb, &QAction::triggered, this, [this] {
        auto path = rdDisplay::compose(this);
        if (!path.isEmpty())
            emit mLayerPanel->layerAddRequested({path});
    });
    connect(calibrate, &QAction::triggered, this,
            [this] { grd::run(this, [this](QString path) { emit mLayerPanel->layerAddRequested({path}); }); });
    connect(viewGrd, &QAction::triggered, this, [this] {
        auto f = QFileDialog::getOpenFileName(this, tr("打开 GRD 后向散射成果"), {},
                                              tr("后向散射 (calibrated.qsar filtered.qsar);;QSAR (*.qsar)"));
        if (!f.isEmpty())
            emit mLayerPanel->layerAddRequested({f});
    });
}
