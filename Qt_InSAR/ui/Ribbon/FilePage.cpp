#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QCursor>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <exception>
#include "app/ApplicationController.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Dialogs/Alos69.h"
#include "ui/Dialogs/Nisar68.h"
#include "ui/Layers/QsarLibrary.h"
#include "ui/Metadata/S1MetadataView.h"
#include "ui/Dialogs/SlcMetadataDialog.h"

// ========================================================================
// 文件 — 按传感器类型打开SAR产品
// ========================================================================
void MainWindow::createCategoryFile(SARibbonCategory* page)
{
    SARibbonPanel* pnlSensor = page->addPanel(QStringLiteral("打开SAR传感器影像"));

    QAction* actOpenS1 =
        createAction(QStringLiteral("Sentinel-1\n(SLC/GRD)"), ":/icon/icon/folder-star.svg", "actOpenS1");
    pnlSensor->addLargeAction(actOpenS1);
    connect(actOpenS1, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 Sentinel-1 产品"), QString(),
                                                    QStringLiteral("Sentinel-1 产品 (*.zip *.SAFE);;"
                                                                   "Burst 提取工件 (*.tif);;"
                                                                   "所有文件 (*.*)"));
        if (path.isEmpty())
            return;

        emit sarProductOpenRequested(path);
    });

    QAction* actOpenNisar =
        createAction(QStringLiteral("NISAR\n(L/S-band)"), ":/icon/icon/folder-checkmark.svg", "actOpenNisar");
    pnlSensor->addLargeAction(actOpenNisar);
    connect(actOpenNisar, &QAction::triggered, this, [this]() {
        QString file = nisar68::open(this);
        if (QFileInfo(file).fileName().compare("report.json", Qt::CaseInsensitive) == 0) {
            try {
                file = nisar68::catalog(file);
            } catch (const std::exception& e) {
                QMessageBox::warning(this, "NISAR", QString::fromUtf8(e.what()));
                return;
            }
        }
        if (!file.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({file});
    });

    QAction* actOpenAlos =
        createAction(QStringLiteral("ALOS-1/2/4\n(PALSAR)"), ":/icon/icon/folder-table.svg", "actOpenAlos");
    pnlSensor->addLargeAction(actOpenAlos);
    connect(actOpenAlos, &QAction::triggered, this, [this]() {
        QMenu menu(this);
        auto first = menu.addMenu("ALOS-1 · PALSAR");
        auto zip = first->addAction("打开 L1.1 ZIP…");
        auto process = first->addAction("InSAR 处理与七景核验…");
        auto second = menu.addAction("ALOS-2 · PALSAR-2");
        auto fourth = menu.addAction("ALOS-4 · PALSAR-3");
        auto selected = menu.exec(QCursor::pos());
        if (!selected || !mLayerPanel)
            return;
        QString path;
        if (selected == zip || selected == process)
            path = alosui::open(this, selected == process);
        else if (selected == second || selected == fourth)
            path = QFileDialog::getExistingDirectory(this, selected == second
                                                               ? QStringLiteral("选择 ALOS-2 CEOS 产品目录")
                                                               : QStringLiteral("选择 ALOS-4 CEOS 产品目录"));
        if (!path.isEmpty())
            emit mLayerPanel->layerAddRequested({path});
    });

    QAction* actOpenTsx =
        createAction(QStringLiteral("TerraSAR-X\n(TDX/PAZ)"), ":/icon/icon/file.svg", "actOpenTsx");
    pnlSensor->addLargeAction(actOpenTsx);
    connect(actOpenTsx, &QAction::triggered, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择 TerraSAR-X 产品目录"));
        if (!dir.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({dir});
    });

    QAction* actOpenGf3 =
        createAction(QStringLiteral("高分三号\n(C-band)"), ":/icon/icon/Align-Center.svg", "actOpenGf3");
    pnlSensor->addLargeAction(actOpenGf3);
    connect(actOpenGf3, &QAction::triggered, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择高分三号产品目录"));
        if (!dir.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({dir});
    });

    SARibbonPanel* pnlGeneral = page->addPanel(QStringLiteral("通用"));

    QAction* actAddRaster =
        createAction(QStringLiteral("添加通用\n栅格图层"), ":/icon/icon/save.svg", "actAddRaster");
    pnlGeneral->addLargeAction(actAddRaster);
    connect(actAddRaster, &QAction::triggered, this, [this]() {
        if (mLayerPanel)
            mLayerPanel->onAddLayer();
    });

    QAction* actOpenQsar =
        createAction(QStringLiteral("打开QSAR\n产品"), ":/icon/icon/presentationFile.svg", "actOpenQsar");
    pnlGeneral->addLargeAction(actOpenQsar);
    auto libraryAction =
        createAction(QStringLiteral("QSAR\n成果库"), ":/icon/icon/folder-stats.svg", "actQsarLibrary");
    pnlGeneral->addLargeAction(libraryAction);
    connect(libraryAction, &QAction::triggered, this, [this] {
        auto paths = qsarCatalog::choose(this);
        if (mLayerPanel)
            for (const auto& path : paths)
                emit mLayerPanel->layerAddRequested({path});
    });
    connect(actOpenQsar, &QAction::triggered, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, QStringLiteral("选择 QSAR 产品文件"), QString(),
                                                 QStringLiteral("QSAR 产品 (*.qsar);;所有文件 (*.*)"));
        if (!f.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({f});
    });

    QAction* actOpen = createAction(QStringLiteral("打开\n项目"), ":/icon/icon/folder-stats.svg", "actOpen");
    pnlGeneral->addLargeAction(actOpen);
    QAction* actSave = createAction(QStringLiteral("保存\n项目"), ":/icon/icon/save.svg", "actSave");
    pnlGeneral->addLargeAction(actSave);

    QAction* actExit = createAction(QStringLiteral("退出"), ":/icon/icon/delete.svg", "actExit");
    pnlGeneral->addLargeAction(actExit);
    connect(actExit, &QAction::triggered, this, [this]() { close(); });

    // XML 元数据检查
    SARibbonPanel* pnlMeta = page->addPanel(QStringLiteral("元数据"));
    QAction* actMeta = createAction(QStringLiteral("SLC XML\n元数据"), ":/icon/icon/help.svg", "actMeta");
    pnlMeta->addLargeAction(actMeta);
    auto inventory =
        createAction(tr("SLC / GRD\n元数据核查"), ":/icon/icon/folder-table.svg", "actS1Inventory");
    pnlMeta->addLargeAction(inventory);
    connect(inventory, &QAction::triggered, this, [this] { s1meta::show(this); });
    connect(actMeta, &QAction::triggered, this, &MainWindow::onShowAnnotationDialog);
}

void MainWindow::onShowAnnotationDialog()
{
    if (!mAppController)
        return;

    auto products = mAppController->loadedProducts();
    if (products.isEmpty()) {
        mMonitorPanel->appendLog(QStringLiteral("请先在文件页加载 SLC 产品"), "#E67E22");
        return;
    }

    // 优先配准页选的主影像, 否则取 registry 中第一个
    QString initialKey =
        mRegParams.masterProductPath.isEmpty() ? mRegParams.masterPath : mRegParams.masterProductPath;
    if (initialKey.isEmpty() || !products.contains(initialKey))
        initialKey = products.firstKey();

    SlcMetadataDialog dlg(products, initialKey, this);
    dlg.exec();
}
