#include "ui/mainwindow.h"
#include <QAction>
#include <QDockWidget>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QStackedWidget>
#include <QTabWidget>
#include <cmath>
#include <qgscoordinatetransform.h>
#include <qgsgeometry.h>
#include <qgsmapcanvas.h>
#include <qgsmaptopixel.h>
#include <qgsproject.h>
#include <qgsrubberband.h>
#include "ui/Layers/LayerPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Map/OverviewWidget.h"
#include "ui/Progress/ProcessingMonitorPanel.h"

void MainWindow::initMapCanvas()
{
    mMapCanvasWidget = new MapCanvasWidget(this);
    mMapCanvasWidget->mapCanvas()->viewport()->installEventFilter(this);
    mMapCanvasWidget->mapCanvas()->installEventFilter(this);
    auto tabs648 = new QTabWidget(this);
    tabs648->addTab(mMapCanvasWidget, tr("地图"));
    setCentralWidget(tabs648);

    connect(mMapCanvasWidget, &MapCanvasWidget::mapClicked, this, [this](const QgsPointXY& /*point*/) {
        mMonitorPanel->appendLog(QStringLiteral("地图点击"), "#888888");
    });
}

void MainWindow::initLayerPanel()
{
    mLayerDock = new QDockWidget(QStringLiteral("图层"), this);
    mLayerDock->setObjectName("LayerDock");
    mLayerDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    mLayerDock->setMinimumWidth(350);
    mLayerDock->resize(340, 600);
    mLayerPanel = new LayerPanel(mLayerDock);
    mLayerDock->setWidget(mLayerPanel);
    addDockWidget(Qt::LeftDockWidgetArea, mLayerDock);
}

void MainWindow::initMonitorPanel()
{
    mMonitorDock = new QDockWidget(QStringLiteral("处理监控"), this);
    mMonitorDock->setObjectName("MonitorDock");
    mMonitorDock->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);
    mMonitorDock->setMinimumHeight(100);
    mMonitorPanel = new ProcessingMonitorPanel(mMonitorDock);
    mMonitorDock->setWidget(mMonitorPanel);
    addDockWidget(Qt::BottomDockWidgetArea, mMonitorDock);
}

void MainWindow::initOverviewPanel()
{
    mOverviewDock = new QDockWidget(QStringLiteral("鹰眼视图"), this);
    mOverviewDock->setObjectName("OverviewDock");
    mOverviewDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    mOverviewDock->setMinimumSize(200, 150);

    mOverviewWidget = new OverviewWidget(mOverviewDock);
    mOverviewWidget->setMainCanvas(mMapCanvasWidget->mapCanvas());
    auto stack = new QStackedWidget(mOverviewDock);
    stack->setObjectName("overviewStack");
    stack->addWidget(mOverviewWidget);
    mOverviewDock->setWidget(stack);

    addDockWidget(Qt::LeftDockWidgetArea, mOverviewDock);

    connect(mMapCanvasWidget, &MapCanvasWidget::canvasExtentChanged, mOverviewWidget,
            &OverviewWidget::onMainExtentChanged);

    connect(mOverviewWidget, &OverviewWidget::extentChangeRequested, mMapCanvasWidget,
            [this](const QgsRectangle& extent) { mMapCanvasWidget->setCanvasExtent(extent); });
}

bool MainWindow::eventFilter(QObject* obj, QEvent* event)
{
    if (mVerticalPoint && mVerticalPoint->isChecked() && mMapCanvasWidget) {
        auto canvas = mMapCanvasWidget->mapCanvas();
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            mVerticalPoint->setChecked(false);
            return true;
        }
        if (obj == canvas->viewport() && event->type() == QEvent::MouseButtonPress) {
            auto mouse = static_cast<QMouseEvent*>(event);
            mVerticalPoint->setChecked(false);
            if (mouse->button() != Qt::LeftButton)
                return true;
            try {
                auto xy = canvas->getCoordinateTransform()->toMapCoordinates(mouse->pos());
                auto from = canvas->mapSettings().destinationCrs();
                auto to = QgsCoordinateReferenceSystem::fromEpsgId(4326);
                QgsCoordinateTransform conversion(from, to, QgsProject::instance());
                if (!from.isValid() || !to.isValid() || !conversion.isValid()) {
                    QMessageBox::warning(this, "高程查询", "请先设置有效的画布坐标系。");
                    return true;
                }
                auto ll = conversion.transform(xy);
                if (!std::isfinite(ll.x()) || !std::isfinite(ll.y()) || std::abs(ll.x()) > 180 ||
                    std::abs(ll.y()) > 90)
                    QMessageBox::warning(this, "高程查询", "画布坐标超出经纬度范围。");
                else
                    runVerticalQuality(false, ll.x(), ll.y());
            } catch (const QgsCsException&) {
                QMessageBox::warning(this, "高程查询", "无法转换画布坐标，请检查画布 CRS。");
            }
            return true;
        }
    }
    if (!burstFrames.isEmpty() && event->type() == QEvent::MouseButtonPress) {
        auto e = static_cast<QMouseEvent*>(event);
        auto canvas = mMapCanvasWidget->mapCanvas();
        if (obj == canvas->viewport() && e->button() == Qt::LeftButton &&
            e->modifiers().testFlag(Qt::AltModifier)) {
            auto pt = canvas->getCoordinateTransform()->toMapCoordinates(e->pos());
            for (int j = 0; j < burstFrames.size(); ++j) {
                if (burstFrames[j]->asGeometry().contains(&pt)) {
                    mLayerPanel->focusBurst(burstFiles[j]);
                    return true;
                }
            }
        }
    }
    return SARibbonMainWindow::eventFilter(obj, event);
}
