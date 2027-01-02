#include "ui/mainwindow.h"
#include "SARibbonCategory.h"
#include "SARibbonPanel.h"
#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include "auxdata/Settings.h"
#include "app/ApplicationController.h"
#include "services/IRegistrationService.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Dialogs/Registration/RegistrationDialog.h"

// ========================================================================
// 影像配准
// ========================================================================
void MainWindow::createCategoryRegistration(SARibbonCategory* page)
{
    // ── Panel 1: 影像选择 ──
    SARibbonPanel* pnlIO = page->addPanel(QStringLiteral("影像选择"));

    QAction* actMaster =
        createAction(QStringLiteral("主产品\n(点击选择)"), ":/icon/icon/save.svg", "actMaster");
    pnlIO->addLargeAction(actMaster);
    connect(actMaster, &QAction::triggered, this, [this]() {
        if (!mAppController)
            return;
        QMenu* menu = mAppController->buildProductMenu(true);
        menu->exec(mapToGlobal(QPoint(width() / 4, height() / 3)));
        menu->deleteLater();
    });

    mLblMasterInfo = new QLabel(QStringLiteral("主: 未选择"), this);
    mLblMasterInfo->setWordWrap(true);
    mLblMasterInfo->setMaximumHeight(36);
    pnlIO->addSmallWidget(mLblMasterInfo);

    QAction* actSlave =
        createAction(QStringLiteral("辅产品\n(点击选择)"), ":/icon/icon/Align-Left.svg", "actSlave");
    pnlIO->addLargeAction(actSlave);
    connect(actSlave, &QAction::triggered, this, [this]() {
        if (!mAppController)
            return;
        QMenu* menu = mAppController->buildProductMenu(false);
        menu->exec(mapToGlobal(QPoint(width() / 4, height() / 3)));
        menu->deleteLater();
    });

    mLblSlaveInfo = new QLabel(QStringLiteral("辅: 未选择"), this);
    mLblSlaveInfo->setWordWrap(true);
    mLblSlaveInfo->setMaximumHeight(36);
    pnlIO->addSmallWidget(mLblSlaveInfo);

    // ── Panel 2: 执行 ──
    SARibbonPanel* pnlExec = page->addPanel(QStringLiteral("执行"));

    QAction* actExecReg = createAction(QStringLiteral("运行配准"), ":/icon/icon/folder-cog.svg", "actExecReg");
    pnlExec->addLargeAction(actExecReg);
    connect(actExecReg, &QAction::triggered, this, [this]() {
        if (mRegParams.masterProductPath.isEmpty() || mRegParams.slaveProductPath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请先选择主影像和辅影像"));
            return;
        }
        RegistrationParams p = collectRegParams();
        mMonitorPanel->appendLog(QStringLiteral("影像配准已启动...\n  主: %1\n  辅: %2")
                                     .arg(mRegParams.masterDisplayName, mRegParams.slaveDisplayName),
                                 "#4A90D9");
        emit registrationRunRequested(p);
    });

    QAction* actAdvReg = createAction(QStringLiteral("配准设置"), ":/icon/icon/layout.svg", "actAdvReg");
    pnlExec->addSmallAction(actAdvReg);
    connect(actAdvReg, &QAction::triggered, this, [this]() {
        RegistrationDialog dlg(this);
        dlg.setParams(collectRegParams());
        if (dlg.exec() == QDialog::Accepted) {
            mRegParams = dlg.params();
            updateImageSelectionLabel(mLblMasterInfo, mRegParams.masterProductPath);
            updateImageSelectionLabel(mLblSlaveInfo, mRegParams.slaveProductPath);
        }
    });

    QAction* actBaseline = createAction(QStringLiteral("基线估算"), ":/icon/icon/redo.svg", "actBaseline");
    pnlExec->addSmallAction(actBaseline);
    connect(actBaseline, &QAction::triggered, this, [this]() {
        if (mRegParams.masterProductPath.isEmpty() || mRegParams.slaveProductPath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请先选择主产品和辅产品"));
            return;
        }
        emit baselineEstimateRequested();
    });

    auto orbitPanel = page->addPanel(tr("轨道"));
    auto settings = createAction(tr("轨道设置"), ":/icon/icon/layout.svg", "actOrbitSettings");
    orbitPanel->addSmallAction(settings);
    connect(settings, &QAction::triggered, this, [this]() {
        auto options = auxdata::Settings::load();
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Sentinel-1 轨道设置"));
        QFormLayout layout(&dialog);
        QLineEdit cache(options.cache);
        cache.setMinimumWidth(420);
        QPushButton choose(tr("选择目录"));
        layout.addRow(&choose, &cache);
        connect(&choose, &QPushButton::clicked, &dialog, [&]() {
            auto dir = QFileDialog::getExistingDirectory(&dialog, tr("选择 POEORB 和 RESORB 的上级目录"),
                                                         cache.text());
            if (!dir.isEmpty())
                cache.setText(dir);
        });
        QCheckBox offline(tr("仅使用本地轨道（离线）"));
        QCheckBox res(tr("精密轨道不齐时允许主辅均使用 RESORB"));
        QCheckBox annotation(tr("无可用轨道对时允许主辅均回退产品内置轨道"));
        offline.setChecked(options.offline);
        res.setChecked(options.res);
        annotation.setChecked(options.annotation);
        layout.addRow(&offline);
        layout.addRow(&res);
        layout.addRow(&annotation);
        layout.addRow(new QLabel(tr("默认先检查缓存和影像旁的 POEORB，缺失时访问 ASF。设置在下次任务生效。")));
        QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout.addRow(&buttons);
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(&buttons, &QDialogButtonBox::accepted, &dialog, [&]() {
            auto dir = QDir::fromNativeSeparators(cache.text().trimmed());
            if (!QDir::isAbsolutePath(dir) || (!offline.isChecked() && !QDir().mkpath(dir))) {
                QMessageBox::warning(&dialog, tr("轨道缓存"), tr("请指定有效的绝对路径并检查写入权限。"));
                return;
            }
            auxdata::Settings{QDir::cleanPath(dir), offline.isChecked(), res.isChecked(),
                              annotation.isChecked()}
                .save();
            dialog.accept();
        });
        dialog.exec();
    });
    auto stop = createAction(tr("取消配准或基线"), ":/icon/icon/redo.svg", "actOrbitCancel");
    orbitPanel->addSmallAction(stop);
    connect(stop, &QAction::triggered, this, [this]() {
        if (mAppController && mAppController->registrationService())
            mAppController->registrationService()->cancel();
    });
    mRegParams.useAutomaticIwRegistration();
}

// ── 配准参数收集 ──
RegistrationParams MainWindow::collectRegParams() const
{
    RegistrationParams p = mRegParams;
    p.useAutomaticIwRegistration();
    return p;
}

// ── 更新主/辅影像选择标签 ──
void MainWindow::updateImageSelectionLabel(QLabel* label, const QString& path)
{
    QString text = label == mLblMasterInfo ? QStringLiteral("主: ") : QStringLiteral("辅: ");
    QFileInfo fi(path);
    QString name = fi.fileName();
    if (name.isEmpty())
        name = path.section('/', -1);
    text += name;
    label->setText(text);
    label->setToolTip(path);
    label->repaint();
}
