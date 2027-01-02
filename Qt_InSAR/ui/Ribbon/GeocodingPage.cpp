#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QComboBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <qgsmapcanvas.h>
#include <qgsproject.h>
#include "app/ApplicationController.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Map/SpatialControls.h"

void MainWindow::initSpatialActions()
{
    auto change = createAction(tr("设置画布 EPSG"), ":/icon/icon/layout.svg", "actTerrainCrs");
    auto projectCrs = createAction(tr("设置工程 EPSG"), ":/icon/icon/layout.svg", "actProjectCrs");
    auto follow = createAction(tr("画布跟随工程"), ":/icon/icon/layout.svg", "actFollowProject");
    mProjectAction = projectCrs;
    mCanvasAction = change;
    mFollowAction = follow;
    change->setToolTip(tr("独立设置画布，不改变工程和产品坐标系"));
    follow->setToolTip(tr("恢复跟随工程坐标系，保留当前地理中心"));
    auto chooseCrs = [this](bool project) {
        if (!mAppController)
            return;
        auto current = project ? QgsProject::instance()->crs()
                               : mMapCanvasWidget->mapCanvas()->mapSettings().destinationCrs();
        int code = current.authid().startsWith("EPSG:") ? current.authid().mid(5).toInt() : 0;
        bool ok = false;
        code = QInputDialog::getInt(this, project ? tr("工程坐标系") : tr("独立画布坐标系"),
                                    tr("水平 EPSG 代码"), code > 0 ? code : 4326, 1, 999999, 1, &ok);
        if (!ok)
            return;
        if (project)
            mAppController->setProjectEpsg(code);
        else
            mAppController->setCanvasEpsg(code);
    };
    connect(change, &QAction::triggered, this, [chooseCrs] { chooseCrs(false); });
    connect(projectCrs, &QAction::triggered, this, [chooseCrs] { chooseCrs(true); });
    connect(follow, &QAction::triggered, this, [this] {
        if (mAppController)
            mAppController->followProject();
    });
}

void MainWindow::addSpatialActions(SARibbonPanel* panel)
{
    panel->addSmallAction(mProjectAction);
    panel->addSmallAction(mCanvasAction);
    panel->addSmallAction(mFollowAction);
}

void MainWindow::showOutputGrid(const QString& file, const QJsonObject& report)
{
    auto rows = spatial::outputRows(report);
    for (int i = 0; i < 3; ++i) {
        if (!mGridRows[i])
            continue;
        mGridRows[i]->setText(rows.at(i));
        mGridRows[i]->setToolTip(file + "\n" + rows.join("\n"));
    }
}

void MainWindow::createCategoryGeocoding(SARibbonCategory* page)
{
    auto panel = page->addPanel(QStringLiteral("距离多普勒定位"));
    auto run =
        createAction(QStringLiteral("雷达解缠相位\n地理编码"), ":/icon/icon/folder-cog.svg", "actExecGeo");
    panel->addLargeAction(run);
    panel->addSmallWidget(new QLabel(QStringLiteral("沿用父干涉产品的轨道、地形与输出格网"), this));
    panel->addSmallWidget(new QLabel(QStringLiteral("分类波段最近邻 · 输出多波段 QSAR"), this));
    auto smooth = new QComboBox(this);
    smooth->addItem(tr("相位 · 最近邻"), false);
    smooth->addItem(tr("相位 · 同连通域双线性（无效邻域回退最近邻）"), true);
    smooth->setToolTip(tr("双线性需要匹配的雷达偏移表。分类波段固定使用最近邻。"));
    panel->addSmallWidget(smooth);
    addSpatialActions(page->addPanel(tr("空间参考")));
    auto gridPanel = page->addPanel(tr("当前输出格网（只读）"));
    const QStringList defaults{tr("输出 CRS  继承父产品"), tr("格网  继承定位表"), tr("间距  继承定位表")};
    for (int i = 0; i < 3; ++i) {
        auto label = mGridRows[i] = new QLabel(defaults.at(i), this);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        gridPanel->addSmallWidget(label);
    }
    connect(run, &QAction::triggered, this, [this, smooth]() {
        auto path = QFileDialog::getOpenFileName(this, tr("选择雷达网格解缠相位"), {},
                                                 tr("解缠相位 (*_unw_phase.tif)"));
        if (mAppController && !path.isEmpty())
            mAppController->geocodeRadar(path, smooth->currentData().toBool());
    });
}
