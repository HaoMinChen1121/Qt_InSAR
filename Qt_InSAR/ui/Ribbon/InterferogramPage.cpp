#include "io/Terrain/TerrainProfileStore.h"
#include "domain/params/ProcessingParameters.h"
#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QSpinBox>
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Dialogs/Interferogram/InterferogramDialog.h"

// ========================================================================
// 干涉图生成
// ========================================================================
void MainWindow::createCategoryInterferogram(SARibbonCategory* page)
{
    SARibbonPanel* pnlIfg = page->addPanel(QStringLiteral("干涉参数"));
    mIfgRgSpin = new QSpinBox(this);
    mIfgRgSpin->setRange(1, 32);
    mIfgRgSpin->setValue(20);
    mIfgRgSpin->setPrefix(QStringLiteral("Rg: "));
    pnlIfg->addSmallWidget(mIfgRgSpin);
    mIfgAzSpin = new QSpinBox(this);
    mIfgAzSpin->setRange(1, 32);
    mIfgAzSpin->setValue(4);
    mIfgAzSpin->setPrefix(QStringLiteral("Az: "));
    pnlIfg->addSmallWidget(mIfgAzSpin);

    auto prefilter = new QCheckBox(tr("生成时用 Goldstein"), this);
    prefilter->setChecked(true);
    pnlIfg->addSmallWidget(prefilter);
    SARibbonPanel* pnlFlat = page->addPanel(QStringLiteral("平地效应"));
    QComboBox* refCombo = new QComboBox(this);
    refCombo->addItems({QStringLiteral("椭球面"), QStringLiteral("外部 DEM"), QStringLiteral("不补偿")});
    connect(refCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        mIfgParams.enableFlatEarth = index != 2;
        mIfgParams.enableDifferential = index == 1;
    });
    pnlFlat->addSmallWidget(refCombo);

    SARibbonPanel* pnlDiff = page->addPanel(QStringLiteral("差分干涉"));
    QAction* actDem = createAction(QStringLiteral("DEM文件"), ":/icon/icon/save.svg", "actDemDiff");
    pnlDiff->addLargeAction(actDem);
    connect(actDem, &QAction::triggered, this, [this]() {
        QString f =
            QFileDialog::getOpenFileName(this, QStringLiteral("选择DEM文件"), QString(),
                                         QStringLiteral("DEM文件 (*.tif *.tiff *.dem);;所有文件 (*.*)"));
        if (!f.isEmpty()) {
            mIfgParams.demPath = f;
            mIfgParams.terrainProfile = TerrainProfile{};
            terrain::ProfileStore::load(f, mIfgParams.terrainProfile);
        }
    });

    SARibbonPanel* pnlExec = page->addPanel(QStringLiteral("执行"));
    QAction* actExecIfg =
        createAction(QStringLiteral("生成干涉图"), ":/icon/icon/folder-cog.svg", "actExecIfg");
    pnlExec->addLargeAction(actExecIfg);
    connect(actExecIfg, &QAction::triggered, this, [this, prefilter]() {
        mIfgParams.prefilter = prefilter->isChecked();
        parameters::multilook(mIfgParams, {{"range", mIfgRgSpin->value()}, {"azimuth", mIfgAzSpin->value()}});
        if (mIfgParams.masterQsarPath.isEmpty() || mIfgParams.slaveQsarPath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"),
                                 QStringLiteral("请在高级参数中指定原始主影像和已配准的辅影像 QSAR"));
            return;
        }
        mMonitorPanel->appendLog(QStringLiteral("干涉图生成已启动..."), "#4A90D9");
        emit interferogramRunRequested(mIfgParams);
    });
    QAction* actAdvIfg = createAction(QStringLiteral("高级参数"), ":/icon/icon/layout.svg", "actAdvIfg");
    pnlExec->addSmallAction(actAdvIfg);
    connect(actAdvIfg, &QAction::triggered, this, [this, refCombo]() {
        InterferogramDialog dlg(this);
        parameters::multilook(mIfgParams, {{"range", mIfgRgSpin->value()}, {"azimuth", mIfgAzSpin->value()}});
        dlg.setParams(mIfgParams);
        if (dlg.exec() == QDialog::Accepted) {
            mIfgParams = dlg.params();
            refCombo->setCurrentIndex(mIfgParams.enableDifferential ? 1 : mIfgParams.enableFlatEarth ? 0 : 2);
            applyIfgParamsToRibbon(mIfgParams);
        }
    });
}

// ── 干涉图参数回写Ribbon ──
void MainWindow::applyIfgParamsToRibbon(const InterferogramParams& p)
{
    if (mIfgRgSpin)
        mIfgRgSpin->setValue(p.rangeLooks);
    if (mIfgAzSpin)
        mIfgAzSpin->setValue(p.azimuthLooks);
}
