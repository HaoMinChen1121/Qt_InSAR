#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QMessageBox>
#include <QTabWidget>
#include <exception>
#include "ui/Layers/LayerPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Metadata/LosLegend.h"
#include "ui/Dialogs/Audit75.h"
#include "ui/Dialogs/InSARCompare75.h"
#include "ui/Dialogs/Deformation/LosDialog.h"
#include "ui/Dialogs/Deformation/LosOpen.h"
#include "ui/Dialogs/Deformation/ProfileDock.h"
#include "ui/Dialogs/Deformation/RegionDock.h"
#include "ui/Dialogs/Deformation/AsfDock.h"

void MainWindow::createCategoryDeformation(SARibbonCategory* page)
{
    auto panel = page->addPanel(tr("视线向相对位移"));
    auto run = createAction(tr("计算 LOS\n位移"), ":/icon/icon/folder-cog.svg", "actExecDef");
    panel->addLargeAction(run);
    auto openLos = createAction(tr("打开 LOS 成果"), ":/icon/icon/folder-star.svg", "actOpenLosResult");
    auto externalLos = createAction(tr("导入外部 LOS"), ":/icon/icon/folder-checkmark.svg", "actImportLosTiff");
    panel->addLargeAction(openLos);
    panel->addLargeAction(externalLos);
    auto loadLos = [this](bool external) {
        try {
            const auto file = losimport::choose(this, external);
            if (file.isEmpty())
                return;
            emit mLayerPanel->layerAddRequested({file});
            mMonitorPanel->appendLog(tr("LOS 成果  ") + file, "#4A90D9");
        } catch (const std::exception& e) {
            QMessageBox::warning(this, "打开 LOS 成果", QString::fromUtf8(e.what()));
        }
    };
    connect(openLos, &QAction::triggered, this, [loadLos] { loadLos(false); });
    connect(externalLos, &QAction::triggered, this, [loadLos] { loadLos(true); });
    losLegend = new LosLegend;
    panel->addLargeWidget(losLegend);
    auto dock = new losprobe::Dock(mMapCanvasWidget->mapCanvas(), this);
    addDockWidget(Qt::BottomDockWidgetArea, dock);
    tabifyDockWidget(mMonitorDock, dock);
    dock->hide();
    auto tools = page->addPanel(tr("空间查询与测量"));
    auto profiles = new losprobe::Profiles(dock, mMapCanvasWidget->mapCanvas(), this);
    addDockWidget(Qt::BottomDockWidgetArea, profiles);
    tabifyDockWidget(mMonitorDock, profiles);
    profiles->hide();
    auto profileAction = createAction(tr("形变剖面"), ":/icon/icon/folder-stats.svg", "actLosProfile");
    tools->addLargeAction(profileAction);
    auto diagnostics = new losprobe::AsfDock(dock, mMapCanvasWidget->mapCanvas(), this,
                                             [this](QString f) { emit mLayerPanel->layerAddRequested({f}); });
    openAsf = [diagnostics](QString dir) { diagnostics->reopen(dir); };
    diagnostics->refresh = [this](QString dir, QJsonObject q) {
        asfPath = dir;
        asfStats = q;
        if (!asfBand.isEmpty() && QFileInfo(asfBand).dir() == QDir(dir))
            showPhaseMetadata(QString(asfBand));
    };
    addDockWidget(Qt::BottomDockWidgetArea, diagnostics);
    tabifyDockWidget(mMonitorDock, diagnostics);
    diagnostics->hide();
    auto asfAction = createAction(tr("ASF 差异诊断"), ":/icon/icon/folder-stats.svg", "actAsfDiagnostics");
    auto quality75 = page->addPanel(tr("质量诊断"));
    quality75->addLargeAction(asfAction);
    auto auditAction75 = createAction(tr("全流程审计"), ":/icon/icon/folder-stats.svg", "actAudit75");
    auto compareAction75 = createAction(tr("InSAR 成果对比"), ":/icon/icon/folder-stats.svg", "actCompare75");
    quality75->addLargeAction(auditAction75);
    quality75->addLargeAction(compareAction75);
    connect(auditAction75, &QAction::triggered, this, [this] {
        audit75::AuditDialog dlg(this);
        dlg.exec();
    });
    connect(compareAction75, &QAction::triggered, this, [this] {
        audit75::CompareDialog dlg(this);
        dlg.exec();
    });
    connect(asfAction, &QAction::triggered, this, [this, diagnostics] {
        if (auto t = qobject_cast<QTabWidget*>(centralWidget()))
            t->setCurrentIndex(0);
        diagnostics->show();
        diagnostics->raise();
    });
    auto regions = new losprobe::Regions(dock, mMapCanvasWidget->mapCanvas(), this);
    addDockWidget(Qt::BottomDockWidgetArea, regions);
    tabifyDockWidget(mMonitorDock, regions);
    regions->hide();
    auto regionAction = createAction(tr("区域统计"), ":/icon/icon/folder-table.svg", "actLosRegions");
    tools->addLargeAction(regionAction);
    connect(regionAction, &QAction::triggered, this, [this, regions] {
        if (auto t = qobject_cast<QTabWidget*>(centralWidget()))
            t->setCurrentIndex(0);
        regions->show();
        regions->raise();
    });
    connect(profileAction, &QAction::triggered, this, [this, profiles] {
        if (auto t = qobject_cast<QTabWidget*>(centralWidget()))
            t->setCurrentIndex(0);
        profiles->start();
    });
    int index = 0;
    for (QString label : QStringList{"点位查询", "添加标注", "距离测量", "面积测量"}) {
        int mode = index++;
        const QStringList icons = {"folder-table", "chinese-char", "Align-Left", "layout"};
        auto act =
            createAction(label, ":/icon/icon/" + icons.at(mode) + ".svg", QString("actLosProbe%1").arg(mode));
        tools->addSmallAction(act);
        connect(act, &QAction::triggered, this, [this, dock, mode] {
            if (auto tabs = qobject_cast<QTabWidget*>(centralWidget()))
                tabs->setCurrentIndex(0);
            dock->start(mode);
        });
    }
    connect(run, &QAction::triggered, this, [this] {
        try {
            auto path = los::dialog(this);
            if (path.isEmpty())
                return;
            mMonitorPanel->appendLog(tr("LOS 位移产品  ") + path, "#4CAF50");
            emit mLayerPanel->layerAddRequested({path});
        } catch (const std::exception& e) {
            QMessageBox::warning(this, "LOS", QString::fromUtf8(e.what()));
        }
    });
}

void MainWindow::cancelDeformationJobs()
{
    for (auto w : findChildren<QWidget*>()) {
        if (auto regions = dynamic_cast<losprobe::Regions*>(w))
            regions->cancelForExit();
        if (auto asf = dynamic_cast<losprobe::AsfDock*>(w))
            asf->cancelForExit();
    }
}
