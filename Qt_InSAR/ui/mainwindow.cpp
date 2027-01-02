#include "ui/mainwindow.h"
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QIcon>
#include <QLineEdit>
#include <QMessageBox>
#include <QTimer>
#include "ui/Ribbon/IconManager.h"
#include "SARibbonBar.h"
#include "SARibbonCategory.h"
#include "SARibbonButtonGroupWidget.h"
#include "SARibbonQuickAccessBar.h"
#include "app/ApplicationController.h"
#include "core/Utilities/Version.h"
#include "ui/Progress/ExitGate.h"
#include "ui/Map/OverviewWidget.h"
#include "ui/Progress/ProcessingMonitorPanel.h"

MainWindow::MainWindow(QWidget* parent) : SARibbonMainWindow(parent)
{
    initUI();
}

MainWindow::~MainWindow() = default;

void MainWindow::initUI()
{
    setWindowTitle(QStringLiteral("InSAR数据处理系统  V" INSAR_VERSION "[*]"));
    setWindowModified(true);
    setWindowIcon(QIcon(":/icon/icon/app.png"));

    initMapCanvas();
    initLayerPanel();
    initMonitorPanel();
    initOverviewPanel();
    initSarMetadataPanel();

    SARibbonBar* ribbonBar = this->ribbonBar();
    setContentsMargins(1, 0, 1, 0);
    ribbonBar->setContentsMargins(4, 0, 4, 0);

    SARibbonCategory* catFile = ribbonBar->addCategoryPage(QStringLiteral("文件"));
    catFile->setObjectName("catFile");
    createCategoryFile(catFile);

    SARibbonCategory* catReg = ribbonBar->addCategoryPage(QStringLiteral("影像配准"));
    catReg->setObjectName("catRegistration");
    createCategoryRegistration(catReg);

    SARibbonCategory* catIfg = ribbonBar->addCategoryPage(QStringLiteral("干涉图生成"));
    catIfg->setObjectName("catInterferogram");
    createCategoryInterferogram(catIfg);

    SARibbonCategory* catFilt = ribbonBar->addCategoryPage(QStringLiteral("滤波与解缠"));
    catFilt->setObjectName("catFilterUnwrap");
    createCategoryFilterUnwrap(catFilt);

    initSpatialActions();
    auto terrainPage = ribbonBar->addCategoryPage(QStringLiteral("DEM / DSM"));
    terrainPage->setObjectName("catTerrain");
    createCategoryTerrain(terrainPage);

    SARibbonCategory* catGeo = ribbonBar->addCategoryPage(QStringLiteral("地理编码"));
    catGeo->setObjectName("catGeocoding");
    createCategoryGeocoding(catGeo);

    SARibbonCategory* catDef = ribbonBar->addCategoryPage(QStringLiteral("形变分析"));
    catDef->setObjectName("catDeformation");
    createCategoryDeformation(catDef);

    SARibbonCategory* catWF = ribbonBar->addCategoryPage(QStringLiteral("工作流"));
    catWF->setObjectName("catWorkflow");
    createCategoryWorkflow(catWF);

    SARibbonCategory* catBatch = ribbonBar->addCategoryPage(QStringLiteral("批处理"));
    catBatch->setObjectName("catBatch");
    createCategoryBatch(catBatch);

    auto grdPage = ribbonBar->addCategoryPage(tr("SAR 预处理"));
    createCategoryPreprocessing(grdPage);

    SARibbonCategory* catTools = ribbonBar->addCategoryPage(QStringLiteral("工具"));
    catTools->setObjectName("catTools");
    createCategoryTools(catTools);

    createQuickAccessBar();
    createRightButtonGroup();

    setMinimumWidth(900);
    setRibbonTheme(SARibbonTheme::RibbonThemeOffice2021Blue);
    ribbonBar->setRibbonStyle(SARibbonBar::RibbonStyleLooseThreeRow);
    showMaximized();
}

QAction* MainWindow::createAction(const QString& text, const QString& iconurl, const QString& objName)
{
    QAction* act = new QAction(QIcon(iconurl), text, this);
    act->setObjectName(objName);
    IconManager::apply(act, objName);
    return act;
}

void MainWindow::createQuickAccessBar()
{
    SARibbonBar* bar = ribbonBar();
    if (!bar)
        return;
    SARibbonQuickAccessBar* qab = bar->quickAccessBar();
    if (!qab)
        return;
    qab->addAction(createAction(QStringLiteral("保存"), ":/icon/icon/save.svg", "actSave"));
    qab->addAction(createAction(QStringLiteral("撤销"), ":/icon/icon/undo.svg", "actUndo"));
    qab->addAction(createAction(QStringLiteral("重做"), ":/icon/icon/redo.svg", "actRedo"));
}

void MainWindow::createRightButtonGroup()
{
    SARibbonBar* bar = ribbonBar();
    if (!bar)
        return;
    SARibbonButtonGroupWidget* group = bar->rightButtonGroup();
    if (!group)
        return;
    QAction* actHelp = createAction(QStringLiteral("帮助"), ":/icon/icon/help.svg", "actHelp");
    group->addAction(actHelp);
    connect(actHelp, &QAction::triggered, this, &MainWindow::onActionHelpTriggered);
}

// ========================================================================
// Slots
// ========================================================================
void MainWindow::onActionHelpTriggered()
{
    QMessageBox::about(this, QStringLiteral("关于"),
                       QStringLiteral("InSAR数据处理系统 V" INSAR_VERSION "\nQt + QGIS + SARibbon\n\n"
                                      "功能模块：影像配准 | 干涉图生成 | 滤波与解缠 | 地理编码 | 形变分析\n"
                                      "可选模块：工作流设计器 | 批处理引擎"));
}

void MainWindow::onUndoActionTriggered()
{
    mMonitorPanel->appendLog(QStringLiteral("撤销"), "#888888");
}

void MainWindow::onRedoActionTriggered()
{
    mMonitorPanel->appendLog(QStringLiteral("重做"), "#888888");
}

void MainWindow::onSearchEditorEditingFinished()
{
    QString text = mSearchEditor ? mSearchEditor->text() : QString();
    if (!text.isEmpty())
        mMonitorPanel->appendLog(QStringLiteral("搜索: %1").arg(text), "#888888");
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (!mAppController) {
        event->accept();
        return;
    }
    if (property("exitFinalizing").toBool()) {
        event->ignore();
        return;
    }
    if (!insar::canClose(
            this, event,
            [this] {
                if (mOverviewWidget)
                    mOverviewWidget->stopForExit();
                cancelTerrainJobs();
                cancelDeformationJobs();
                mAppController->beginExit();
            },
            [this] {
                QStringList waits;
                if (mOverviewWidget && mOverviewWidget->exitPending())
                    waits << tr("鹰眼渲染");
                if (mAppController && mAppController->exitPending())
                    waits << tr("SAR 计算");
                int workers = insar::pendingWindowJobs(this);
                if (workers)
                    waits << tr("窗口任务 %1").arg(workers);
                setWindowTitle(waits.isEmpty() ? tr("正在退出，释放地图资源…")
                                               : tr("正在退出，等待 %1…").arg(waits.join(" / ")));
                return !waits.isEmpty();
            }))
        return;
    setProperty("exitFinalizing", true);
    mAppController->shutdown();
    event->accept();
    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
}
