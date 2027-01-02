#include "domain/params/ProcessingParameters.h"
#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QSpinBox>
#include <exception>
#include "app/ApplicationController.h"
#include "products/ProductDirectory.h"
#include "products/Stage.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Radar/NisarWindow.h"
#include "ui/Radar/NisarSwipe.h"
#include "ui/Dialogs/Filter/FilterUnwrappingDialog.h"

// ========================================================================
// 滤波与解缠
// ========================================================================
void MainWindow::createCategoryFilterUnwrap(SARibbonCategory* page)
{
    // ── Panel 1: 输入产品 (Product 驱动: 选干涉产品 qsar) ──
    SARibbonPanel* pnlInput = page->addPanel(QStringLiteral("输入产品"));
    QAction* actPickIfg =
        createAction(QStringLiteral("干涉或滤波\n选择产品"), ":/icon/icon/folder-stats.svg", "actPickIfg");
    pnlInput->addLargeAction(actPickIfg);
    connect(actPickIfg, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择干涉图或滤波产品 (qsar)"),
                                                          QString(), QStringLiteral("QSAR 产品 (*.qsar)"));
        if (path.isEmpty())
            return;
        auto kind = stage::read(path)["productType"].toString();
        if (kind == "NISAR_RUNW" || kind == "NISAR_GUNW") {
            QMessageBox::warning(this, tr("输入"), tr("该产品已经解缠，请选择 NISAR RIFG 的 nisar.qsar"));
            return;
        }
        if (kind == "NISAR_RIFG") {
            mUnwrapMethodCombo->setCurrentIndex(2);
            mSolver646->setCurrentIndex(0);
        }
        if (kind != "Interferogram" && kind != "FilteredPhase" && kind != "NISAR_RIFG") {
            QMessageBox::warning(this, tr("输入"), tr("请选择干涉或滤波产品"));
            return;
        }
        if (kind == "FilteredPhase") {
            mUnwrapMethodCombo->setCurrentIndex(1);
            if (!nisar14::info(path).isEmpty())
                mSolver646->setCurrentIndex(0);
        }
        mFilterProductLabel->setToolTip(path);
        mFilterUnwrapParams.inputProductId = path;
        mFilterProductLabel->setText(QStringLiteral("输入: %1").arg(QFileInfo(path).dir().dirName()));
        // 从产品自描述刷新极化列表 (Product 驱动, 不硬编码; 默认全部极化)
        if (mAppController) {
            if (!mAppController->productManager()->registerProduct(path))
                return;
            InterferogramProduct prod = mAppController->productManager()->interferogram(path);
            const auto pols = prod.polarizations();
            if (!pols.isEmpty()) {
                mFilterPolCombo->clear();
                mFilterPolCombo->addItem(QStringLiteral("全部极化"));
                mFilterPolCombo->addItems(pols);
                mFilterPolCombo->setCurrentIndex(kind == "NISAR_RIFG"  ? 1
                                                 : pols.contains("VV") ? pols.indexOf("VV") + 1
                                                                       : 0);
            }
        }
    });
    mFilterProductLabel = new QLabel(QStringLiteral("输入: 未选择"), this);
    mFilterProductLabel->setWordWrap(true);
    mFilterProductLabel->setMaximumHeight(36);
    pnlInput->addSmallWidget(mFilterProductLabel);
    mFilterPolCombo = new QComboBox(this);
    mFilterPolCombo->addItems({QStringLiteral("全部极化"), QStringLiteral("VV"), QStringLiteral("VH")});
    pnlInput->addSmallWidget(mFilterPolCombo);

    // ── Panel 2: 雷达网格滤波 ──
    auto exportQA = createAction(tr("导出质量包"), ":/icon/icon/folder-stats.svg", "exportQA647");
    pnlInput->addSmallAction(exportQA);
    connect(exportQA, &QAction::triggered, this, [this]() {
        QStringList files;
        do {
            auto f = QFileDialog::getOpenFileName(this, tr("选择任务产品或质量报告"), {},
                                                  tr("成果 (*.qsar *.json)"));
            if (f.isEmpty())
                return;
            files << f;
        } while (
            QMessageBox::question(this, tr("整合质量报告"), tr("继续添加另一个阶段或对照组？选择否立即导出。"),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes);
        try {
            QMessageBox::information(this, tr("质量包已生成"), stage::archive(files.first(), files));
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("导出失败"), QString::fromUtf8(e.what()));
        }
    });
    auto transfer = createAction(tr("复制产品"), ":/icon/icon/save.svg", "portable649");
    pnlInput->addSmallAction(transfer);
    connect(transfer, &QAction::triggered, this, [this]() {
        auto f = QFileDialog::getOpenFileName(
            this, tr("选择要复制的产品"), {},
            tr("产品 (filtered.qsar unwrapped.qsar geocoded.qsar displacement.qsar)"));
        if (f.isEmpty())
            return;
        auto dest =
            QFileDialog::getExistingDirectory(this, tr("选择目标位置（复制当前阶段、报告和雷达定位表）"));
        if (dest.isEmpty())
            return;
        try {
            QMessageBox::information(this, tr("复制完成"), stage::portable(f, dest));
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("复制失败"), QString::fromUtf8(e.what()));
        }
    });
    auto cleanup = createAction(tr("清理成果"), ":/icon/icon/folder-stats.svg", "cleanup648");
    pnlInput->addSmallAction(cleanup);
    connect(cleanup, &QAction::triggered, this, [this]() {
        auto f = QFileDialog::getOpenFileName(this, tr("选择未使用的地理编码成果或已完成的解缠产品"), {},
                                              tr("产品 (geocoded.qsar unwrapped.qsar)"));
        if (f.isEmpty())
            return;
        QFileInfo info(f);
        QDir dir = info.dir();
        auto root = stage::read(f);
        QStringList paths;
        if (!info.isSymLink() && !QFileInfo(dir.absolutePath()).isSymLink() &&
            root["format"].toString() == "QSAR-1.0") {
            const auto runInfo = productdir::origin(f);
            const bool namedS1 =
                runInfo["sensor"].toString() == "S1" && runInfo["directory"].toString() == dir.dirName();
            if (info.fileName() == "geocoded.qsar" &&
                (dir.dirName().startsWith("S1_GEO_") ||
                 (namedS1 && runInfo["stage"].toString() == "06_GEOCODE")) &&
                root["productType"].toString() == "GeocodedPhase") {
                QStringList allow{"geocoded.qsar", "geocoded_quality.json"};
                if (namedS1)
                    allow << "processing.json";
                for (auto b : root["bands"].toArray())
                    allow << b.toObject()["file"].toString();
                bool ok = true;
                for (auto e :
                     dir.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System))
                    if (!e.isFile() || e.isSymLink() || !allow.contains(e.fileName()))
                        ok = false;
                if (ok)
                    paths << dir.absolutePath();
            } else if (info.fileName() == "unwrapped.qsar" &&
                       (dir.dirName().startsWith("S1_UNW_") ||
                        (namedS1 && runInfo["stage"].toString() == "05_UNWRAP")) &&
                       dir.exists("unwrap_quality.json")) {
                for (auto n : {"phase.bin", "mask.bin", "corr.bin", "cc.bin", "result.bin"}) {
                    QFileInfo e(dir.filePath(n));
                    if (e.isFile() && !e.isSymLink())
                        paths << e.absoluteFilePath();
                }
            }
        }
        if (paths.isEmpty()) {
            QMessageBox::information(this, tr("清理"), tr("没有可清理的缓存，或目录包含其他文件。"));
            return;
        }
        qint64 bytes = 0;
        for (auto path : paths) {
            if (QFileInfo(path).isDir()) {
                for (auto e : QDir(path).entryInfoList(QDir::Files | QDir::Hidden))
                    bytes += e.size();
            } else
                bytes += QFileInfo(path).size();
        }
        if (QMessageBox::warning(
                this, tr("移至回收站 · %1 MiB").arg(bytes / 1048576., 0, 'f', 2),
                tr("请确认产品已从图层移除、无任务或工程引用。目录将整组移至回收站。继续？\n%1")
                    .arg(paths.join("\n")),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        for (auto path : paths)
            if (!QFile::moveToTrash(path)) {
                QMessageBox::warning(this, tr("无法移至回收站"), path);
                return;
            }
        QMessageBox::information(this, tr("清理"), tr("已移至回收站。"));
    });
    SARibbonPanel* pnlFilt = page->addPanel(QStringLiteral("滤波"));
    mFilterMethodCombo = new QComboBox(this);
    mFilterMethodCombo->addItems({QStringLiteral("Goldstein")});
    mFilterMethodCombo->setCurrentIndex(0);
    pnlFilt->addSmallWidget(mFilterMethodCombo);
    mFilterAlphaSpin = new QDoubleSpinBox(this);
    mFilterAlphaSpin->setRange(0.1, 1.0);
    mFilterAlphaSpin->setSingleStep(0.1);
    mFilterAlphaSpin->setValue(mFilterUnwrapParams.filter.goldsteinAlpha);
    mFilterAlphaSpin->setPrefix(QStringLiteral("α: "));
    pnlFilt->addSmallWidget(mFilterAlphaSpin);
    mFilterWinSpin = new QSpinBox(this);
    mFilterWinSpin->setRange(8, 256);
    mFilterWinSpin->setValue(32);
    mFilterWinSpin->setPrefix(QStringLiteral("窗口: "));
    pnlFilt->addSmallWidget(mFilterWinSpin);

    // ── Panel 3: 质量引导解缠 ──
    SARibbonPanel* pnlUnwrap = page->addPanel(QStringLiteral("相位解缠"));
    mUnwrapMethodCombo = new QComboBox(this);
    mUnwrapMethodCombo->addItems({QStringLiteral("地图 · 复用产品相位"), QStringLiteral("雷达 · 已滤波"),
                                  QStringLiteral("雷达 · 重新滤波并解缠"), QStringLiteral("雷达 · 仅滤波")});
    pnlUnwrap->addSmallWidget(mUnwrapMethodCombo);
    mSolver646 = new QComboBox(this);
    mSolver646->addItems({"SNAPHU · DEFO", "质量引导"});
    pnlUnwrap->addSmallWidget(mSolver646);
    auto syncGrid = [this](int index) {
        mSolver646->setEnabled(index != 3);
        if (mCohSpin)
            mCohSpin->setEnabled(index != 3);
        mFilterMethodCombo->setEnabled(index >= 2);
        mFilterAlphaSpin->setEnabled(index >= 2);
        mFilterWinSpin->setEnabled(index >= 2);
    };
    connect(mUnwrapMethodCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, syncGrid);
    syncGrid(0);
    mCohSpin = new QDoubleSpinBox(this);
    mCohSpin->setRange(0, 1);
    mCohSpin->setSingleStep(0.05);
    mCohSpin->setValue(mFilterUnwrapParams.unwrap.coherenceThreshold);
    mCohSpin->setPrefix(QStringLiteral("相干: "));
    pnlUnwrap->addSmallWidget(mCohSpin);

    // ── Panel 4: 执行 ──
    SARibbonPanel* pnlExec = page->addPanel(QStringLiteral("执行"));
    QAction* actExecFW =
        createAction(QStringLiteral("运行滤波解缠"), ":/icon/icon/folder-cog.svg", "actExecFW");
    pnlExec->addLargeAction(actExecFW);
    auto cancel646 = createAction(QStringLiteral("取消任务"), ":/icon/icon/layout.svg", "cancel646");
    pnlExec->addSmallAction(cancel646);
    auto swipe14 = createAction(tr("滤波卷帘与剖面"), ":/icon/icon/layout.svg", "nisarSwipe14");
    pnlExec->addSmallAction(swipe14);
    connect(swipe14, &QAction::triggered, this, [this] { nisar14::swipe(this); });
    connect(cancel646, &QAction::triggered, this, &MainWindow::cancelFilterUnwrap);
    connect(actExecFW, &QAction::triggered, this, [this]() {
        FilterUnwrapParams p = collectFilterUnwrapParams();
        const int fft = p.filter.goldsteinWindowSize;
        if (p.unwrap.mode >= 2 && (fft & (fft - 1))) {
            QMessageBox::warning(this, tr("滤波设置"), tr("FFT 窗口请选择 8、16、32、64、128 或 256"));
            return;
        }
        if (p.inputProductId.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"),
                                 QStringLiteral("请先选择干涉图或滤波产品 (qsar)"));
            return;
        }
        p.filter.rifgWindow = {};
        p.filter.looksWindow = {};
        p.filter.rifgAmplitude = false;
        p.unwrap.nisarWindow = {};
        if (!nisar14::choose(this, p.inputProductId, p.filter, p.unwrap))
            return;
        mMonitorPanel->appendLog(QStringLiteral("滤波与解缠已启动..."), "#4A90D9");
        emit filterUnwrapRunRequested(p);
    });
    QAction* actAdvFW = createAction(QStringLiteral("高级参数"), ":/icon/icon/layout.svg", "actAdvFW");
    pnlExec->addSmallAction(actAdvFW);
    connect(actAdvFW, &QAction::triggered, this, [this]() {
        mFilterUnwrapParams = collectFilterUnwrapParams();
        FilterUnwrappingDialog dlg(this);
        dlg.setFilterParams(mFilterUnwrapParams.filter);
        dlg.setUnwrappingParams(mFilterUnwrapParams.unwrap);
        if (dlg.exec() == QDialog::Accepted) {
            mFilterUnwrapParams.filter = dlg.filterParams();
            mFilterUnwrapParams.unwrap = dlg.unwrappingParams();
            applyFilterUnwrapParamsToRibbon(mFilterUnwrapParams);
        }
    });
}

FilterUnwrapParams MainWindow::collectFilterUnwrapParams() const
{
    FilterUnwrapParams p = mFilterUnwrapParams;
    if (mFilterPolCombo && !mFilterPolCombo->currentText().isEmpty()) {
        // "全部极化" → 空串, 由控制器从产品自描述解析全部极化
        p.filter.polarization = mFilterPolCombo->currentText().contains(QStringLiteral("全部"))
                                    ? QString()
                                    : mFilterPolCombo->currentText();
    }
    parameters::filter(p.filter, {{"alpha",mFilterAlphaSpin->value()},
                                  {"window",mFilterWinSpin->value()}});
    p.unwrap.mode = mUnwrapMethodCombo->currentIndex();
    p.unwrap.snaphu = mSolver646->currentIndex() == 0;
    p.unwrap.mapGrid = p.unwrap.mode == 0;
    parameters::unwrap(p.unwrap, {{"threshold",mCohSpin->value()}});
    return p;
}

void MainWindow::applyFilterUnwrapParamsToRibbon(const FilterUnwrapParams& p)
{
    mFilterAlphaSpin->setValue(p.filter.goldsteinAlpha);
    mFilterWinSpin->setValue(p.filter.goldsteinWindowSize);
    mUnwrapMethodCombo->setCurrentIndex(p.unwrap.mode);
    mCohSpin->setValue(p.unwrap.coherenceThreshold);
}
