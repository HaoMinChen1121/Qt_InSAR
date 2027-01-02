#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include "ui/Layers/LayerPanel.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Dialogs/WorkflowPanel.h"
#include "ui/Progress/ComputePanel.h"
#include "ui/Dialogs/BurstExtract/BurstExtractDialog.h"

void MainWindow::createCategoryWorkflow(SARibbonCategory* page)
{
    SARibbonPanel* pnl = page->addPanel(QStringLiteral("工程管理"));
    QAction* actNew = createAction(QStringLiteral("添加步骤"), ":/icon/icon/file.svg", "actNewWF");
    pnl->addLargeAction(actNew);
    QAction* actSave = createAction(QStringLiteral("保存工程"), ":/icon/icon/save.svg", "actSaveWF");
    pnl->addLargeAction(actSave);
    QAction* actLoad = createAction(QStringLiteral("打开工程"), ":/icon/icon/folder-stats.svg", "actLoadWF");
    pnl->addLargeAction(actLoad);
    QAction* actRun = createAction(QStringLiteral("编辑与运行"), ":/icon/icon/folder-cog.svg", "actRunWF");
    pnl->addLargeAction(actRun);
    connect(actNew, &QAction::triggered, this, [this] { pipeline7::showPlan(this, false, true); });
    connect(actRun, &QAction::triggered, this, [this] { pipeline7::showPlan(this); });
}

// ========================================================================
// 批处理
// ========================================================================
void MainWindow::createCategoryBatch(SARibbonCategory* page)
{
    auto panel = page->addPanel(QStringLiteral("处理队列"));
    auto add = createAction(QStringLiteral("添加任务"), ":/icon/icon/save.svg", "actAddPair");
    auto load = createAction(QStringLiteral("导入计划"), ":/icon/icon/folder-stats.svg", "actImportList");
    auto run = createAction(QStringLiteral("队列与报告"), ":/icon/icon/folder-cog.svg", "actStartBatch");
    for (auto action : {add, load, run})
        panel->addLargeAction(action);
    connect(add, &QAction::triggered, this, [this] { pipeline7::showPlan(this, true, true); });
    connect(load, &QAction::triggered, this, [this] { pipeline7::showPlan(this, true, false, true); });
    connect(run, &QAction::triggered, this, [this] { pipeline7::showPlan(this, true); });
}

void MainWindow::createCategoryTools(SARibbonCategory* page)
{
    SARibbonPanel* pnlData = page->addPanel(QStringLiteral("数据工具"));
    auto resources =
        createAction(QStringLiteral("计算资源设置"), ":/icon/icon/layout.svg", "actComputeSettings");
    pnlData->addLargeAction(resources);
    connect(resources, &QAction::triggered, this, [this] { compute::settings(this); });
    QAction* actBurstExtract =
        createAction(QStringLiteral("Burst\n提取"), ":/icon/icon/layout.svg", "actBurstExtract");
    pnlData->addLargeAction(actBurstExtract);
    connect(actBurstExtract, &QAction::triggered, this, [this]() {
        BurstExtractDialog dlg(this);
        connect(&dlg, &BurstExtractDialog::extracted, this, [this](QString path) {
            mMonitorPanel->appendLog("Burst  " + path, "#4CAF50");
            emit mLayerPanel->layerAddRequested({path});
        });
        dlg.exec();
    });
}
