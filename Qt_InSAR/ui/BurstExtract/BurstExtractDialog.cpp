#include "BurstExtractDialog.h"
#include "dataaccess/SarProductFactory.h"
#include "dataaccess/BurstLocator.h"
#include "dataaccess/impl/BurstView.h"
#include "dataaccess/impl/BurstExtractor.h"
#include "dataaccess/impl/QsarIO.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QTabWidget>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QHeaderView>
#include <QCheckBox>
#include <QLabel>
#include <QFileDialog>
#include <QMessageBox>
#include <QFileInfo>
#include <QDir>
#include <QApplication>
#include <QCloseEvent>
#include <QtConcurrent/QtConcurrentRun>
#include <QDebug>
#include <limits>

BurstExtractDialog::BurstExtractDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Burst 提取工具 (非破坏性)"));
    resize(1400, 920);
    setMinimumSize(860, 600);

    QPushButton* btnBrowse = nullptr;
    QPushButton* btnOut = nullptr;
    QPushButton* btnAll = nullptr;
    QPushButton* btnNone = nullptr;

    auto* root = new QVBoxLayout(this);
    auto* tabs = new QTabWidget;

    // ══ Tab 0: 输入 ══
    auto* tab0 = new QWidget;
    auto* v0 = new QVBoxLayout(tab0);
    {
        auto* grpSrc = new QGroupBox(QStringLiteral("数据源"));
        auto* fSrc = new QFormLayout(grpSrc);
        mSourceType = new QComboBox;
        mSourceType->addItem(QStringLiteral("Sentinel-1 SAFE (ZIP 或 .SAFE 目录)"));
        mSourceType->addItem(QStringLiteral("registered QSAR 产品 (.qsar)"));
        fSrc->addRow(QStringLiteral("源类型"), mSourceType);

        auto* hPath = new QHBoxLayout;
        mSourcePath = new QLineEdit;
        btnBrowse = new QPushButton(QStringLiteral("浏览..."));
        mLoadBtn = new QPushButton(QStringLiteral("载入 burst 列表"));
        hPath->addWidget(mSourcePath, 1);
        hPath->addWidget(btnBrowse);
        hPath->addWidget(mLoadBtn);
        fSrc->addRow(QStringLiteral("源路径"), hPath);
        v0->addWidget(grpSrc);

        auto* grpBand = new QGroupBox(QStringLiteral("波段与 burst 选择"));
        auto* vBand = new QVBoxLayout(grpBand);
        auto* hBand = new QHBoxLayout;
        mSwathCombo = new QComboBox;
        mPolCombo = new QComboBox;
        hBand->addWidget(new QLabel(QStringLiteral("子条带")));
        hBand->addWidget(mSwathCombo, 1);
        hBand->addWidget(new QLabel(QStringLiteral("极化")));
        hBand->addWidget(mPolCombo, 1);
        vBand->addLayout(hBand);

        mBurstTable = new QTableWidget;
        mBurstTable->setColumnCount(6);
        mBurstTable->setHorizontalHeaderLabels(
            {QStringLiteral("选择"), QStringLiteral("Burst#"),
             QStringLiteral("firstLine"), QStringLiteral("lines"),
             QStringLiteral("samples"), QStringLiteral("azimuthTime")});
        mBurstTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        mBurstTable->setColumnWidth(0, 48);
        mBurstTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
        mBurstTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        mBurstTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        vBand->addWidget(mBurstTable, 1);

        auto* hSel = new QHBoxLayout;
        btnAll = new QPushButton(QStringLiteral("全选"));
        btnNone = new QPushButton(QStringLiteral("全不选"));
        hSel->addWidget(btnAll);
        hSel->addWidget(btnNone);
        hSel->addStretch(1);
        hSel->addWidget(new QLabel(QStringLiteral("角色前缀")));
        mRolePrefix = new QLineEdit(QStringLiteral("Master"));
        mRolePrefix->setMaximumWidth(160);
        hSel->addWidget(mRolePrefix);
        vBand->addLayout(hSel);
        v0->addWidget(grpBand, 1);
    }
    tabs->addTab(tab0, tr("输入"));

    // ══ Tab 1: 输出 ══
    auto* tab1 = new QWidget;
    auto* v1 = new QVBoxLayout(tab1);
    {
        auto* grpOut = new QGroupBox(QStringLiteral("输出设置"));
        auto* fOut = new QFormLayout(grpOut);
        auto* hOut = new QHBoxLayout;
        mOutputDir = new QLineEdit;
        btnOut = new QPushButton(QStringLiteral("浏览..."));
        hOut->addWidget(mOutputDir, 1);
        hOut->addWidget(btnOut);
        fOut->addRow(QStringLiteral("输出目录"), hOut);
        mOverwrite = new QCheckBox(QStringLiteral("覆盖已存在的输出文件"));
        fOut->addRow(QString(), mOverwrite);
        v1->addWidget(grpOut);

        auto* grpInfo = new QGroupBox(QStringLiteral("说明"));
        auto* vInfo = new QVBoxLayout(grpInfo);
        auto* lblInfo = new QLabel(
            QStringLiteral("输出: {输出目录}/{角色}_{采集日期}_{子条带}_{极化}_B{NN}.tif (CFloat32 复数) + 同名 .json 元数据\n"
                           "例: Master_20211118_IW2_VV_B05.tif (日期未知时省略日期段)\n"
                           "源产品全程只读, 不做任何修改; 输出为独立测试工件。"));
        lblInfo->setWordWrap(true);
        vInfo->addWidget(lblInfo);
        v1->addWidget(grpInfo);
        v1->addStretch(1);
    }
    tabs->addTab(tab1, tr("输出"));

    root->addWidget(tabs, 1);

    mStatus = new QLabel(QStringLiteral("就绪"));
    root->addWidget(mStatus);

    auto* hBtn = new QHBoxLayout;
    hBtn->addStretch(1);
    mRunBtn = new QPushButton(QStringLiteral("提取"));
    auto* btnClose = new QPushButton(QStringLiteral("关闭"));
    hBtn->addWidget(mRunBtn);
    hBtn->addWidget(btnClose);
    root->addLayout(hBtn);

    connect(btnBrowse, &QPushButton::clicked, this, &BurstExtractDialog::browseSource);
    connect(btnOut, &QPushButton::clicked, this, &BurstExtractDialog::browseOutput);
    connect(mLoadBtn, &QPushButton::clicked, this, &BurstExtractDialog::loadSource);
    connect(mSwathCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &BurstExtractDialog::onSwathPolChanged);
    connect(mPolCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &BurstExtractDialog::onSwathPolChanged);
    connect(btnAll, &QPushButton::clicked, this, &BurstExtractDialog::selectAllBursts);
    connect(btnNone, &QPushButton::clicked, this, &BurstExtractDialog::clearBurstSelection);
    connect(mRunBtn, &QPushButton::clicked, this, &BurstExtractDialog::startExtract);
    connect(btnClose, &QPushButton::clicked, this, &QDialog::reject);
}

BurstExtractDialog::~BurstExtractDialog()
{
    delete mProduct;
}

void BurstExtractDialog::closeEvent(QCloseEvent* e)
{
    if (mRunning) {
        mStatus->setText(QStringLiteral("提取进行中, 请等待完成"));
        e->ignore();
        return;
    }
    QDialog::closeEvent(e);
}

void BurstExtractDialog::browseSource()
{
    QString path;
    if (mSourceType->currentIndex() == 0) {
        path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 Sentinel-1 SAFE"),
            QString(), QStringLiteral("SAFE (*.zip *.SAFE);;所有文件 (*.*)"));
    } else {
        path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 QSAR 产品"),
            QString(), QStringLiteral("QSAR (*.qsar)"));
    }
    if (!path.isEmpty()) {
        mSourcePath->setText(path);
        if (mOutputDir->text().isEmpty())
            mOutputDir->setText(QFileInfo(path).absolutePath() + "/BurstTest");
    }
}

void BurstExtractDialog::browseOutput()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择输出目录"), mOutputDir->text());
    if (!dir.isEmpty()) mOutputDir->setText(dir);
}

QVector<BurstExtractDialog::LoadedBand> BurstExtractDialog::loadFromSafe(
    const QString& path, QString* err)
{
    QVector<LoadedBand> out;
    delete mProduct;
    mProduct = createSarProduct(path);
    if (!mProduct || !mProduct->open(path)) {
        delete mProduct;
        mProduct = nullptr;
        if (err) *err = QStringLiteral("无法打开 SAFE 产品: %1").arg(path);
        return out;
    }
    for (const auto& b : mProduct->bands()) {
        const auto bursts = BurstLocator::fromBand(b);
        if (bursts.isEmpty()) continue;
        const QString v = BurstLocator::validate(
            bursts, b.linesPerBurst * b.burstCount);
        if (!v.isEmpty())
            qWarning() << "[BurstExtract]" << b.subSwath << b.polarization
                       << "validate:" << v;
        // 采集日期: 首 burst 方位时间 (annotation) 优先, 回退产品采集开始时间
        QString date;
        if (!b.burstAzimuthTimes.isEmpty() && b.burstAzimuthTimes.first().isValid())
            date = b.burstAzimuthTimes.first().toString(QStringLiteral("yyyyMMdd"));
        else if (mProduct->sensorInfo().acquisitionStart.isValid())
            date = mProduct->sensorInfo().acquisitionStart.toString(QStringLiteral("yyyyMMdd"));
        LoadedBand lb;
        lb.swath = b.subSwath;
        lb.pol = b.polarization;
        lb.rasterPath = b.rasterPath;
        lb.date = date;
        lb.bursts = bursts;
        lb.sensorInfo = mProduct->sensorInfo();
        lb.orbitVectors = mProduct->orbitStateVectors();
        lb.orbitDirection = mProduct->sensorInfo().orbitDirection;
        lb.source = QStringLiteral("SAFE");
        lb.steeringRate = b.azimuthSteeringRate;
        // DC 多项式: annotation dopplerEstimates 按 burst 方位时间匹配
        // (5000ms 窗, 与 InterferogramServiceImpl 的 masterDcPoly 提取同约定)
        const SlcAnnotation ann =
            mProduct->allAnnotations().value(b.subSwath + "/" + b.polarization);
        if (!ann.dopplerEstimates.isEmpty()) {
            for (int i = 0; i < lb.bursts.size(); ++i) {
                const QDateTime& bt = lb.bursts[i].azimuthTime;
                if (!bt.isValid()) continue;
                const DopplerEstimate* best = nullptr;
                qint64 bestDt = std::numeric_limits<qint64>::max();
                for (const auto& de : ann.dopplerEstimates) {
                    if (!de.azimuthTime.isValid()) continue;
                    const qint64 dt = qAbs(de.azimuthTime.msecsTo(bt));
                    if (dt < bestDt) { bestDt = dt; best = &de; }
                }
                if (best && bestDt < 5000 && !best->dataDcPoly.isEmpty()) {
                    lb.bursts[i].dataDcPoly = best->dataDcPoly;
                    lb.bursts[i].dcT0 = best->t0;
                }
            }
        }
        out.append(lb);
    }
    if (out.isEmpty() && err)
        *err = QStringLiteral("产品中没有可用的 TOPS burst 波段");
    return out;
}

QVector<BurstExtractDialog::LoadedBand> BurstExtractDialog::loadFromQsar(
    const QString& path, QString* err)
{
    QVector<LoadedBand> out;
    QsarProduct qsar = QsarIO::read(path);   // read() 已把 band 路径补全为绝对路径
    if (qsar.bands.isEmpty()) {
        if (err) *err = QStringLiteral("QSAR 产品无波段: %1").arg(QsarIO::lastError());
        return out;
    }
    // 采集日期: 注册产品数据属于辅影像 → pair.slaveTime, 回退 pair.masterTime
    QString date;
    auto parseDate = [](const QString& iso) {
        const QDateTime t = QDateTime::fromString(iso, Qt::ISODate);
        return t.isValid() ? t.toString(QStringLiteral("yyyyMMdd")) : QString();
    };
    date = parseDate(qsar.metadata.pair.slaveTime);
    if (date.isEmpty()) date = parseDate(qsar.metadata.pair.masterTime);

    // 配准上下文 (尽力): 轨道取注册产品落盘的 master 轨道 (数据在 master 几何上)
    SarSensorInfo sensorInfo;
    sensorInfo.sensorType = QStringLiteral("Sentinel-1");
    sensorInfo.acquisitionMode = QStringLiteral("IW");
    sensorInfo.productType = SarProductType::SLC;
    sensorInfo.wavelength = qsar.metadata.processing.interferogram.wavelength;
    QList<OrbitStateVector> orbitVectors;
    QString orbitDirection;
    if (!qsar.metadata.orbitMaster.stateVectors.isEmpty()) {
        orbitVectors = qsar.metadata.orbitMaster.stateVectors.toList();
        orbitDirection = qsar.metadata.orbitMaster.direction;
    } else if (!qsar.metadata.orbitSlave.stateVectors.isEmpty()) {
        orbitVectors = qsar.metadata.orbitSlave.stateVectors.toList();
        orbitDirection = qsar.metadata.orbitSlave.direction;
    }

    for (const auto& b : qsar.bands) {
        const auto bursts = BurstLocator::fromQsarBand(b);
        if (bursts.isEmpty() || b.file.isEmpty()) continue;
        LoadedBand lb;
        lb.swath = b.subSwath;
        lb.pol = b.polarization;
        lb.rasterPath = b.file;
        lb.date = date;
        lb.bursts = bursts;
        lb.sensorInfo = sensorInfo;
        lb.orbitVectors = orbitVectors;
        lb.orbitDirection = orbitDirection;
        lb.source = QStringLiteral("registered_qsar");
        out.append(lb);
    }
    if (out.isEmpty() && err)
        *err = QStringLiteral("QSAR 产品中没有可用的 burst 元数据");
    return out;
}

void BurstExtractDialog::loadSource()
{
    const QString path = mSourcePath->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请先选择源路径"));
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString err;
    mBands = (mSourceType->currentIndex() == 0)
        ? loadFromSafe(path, &err)
        : loadFromQsar(path, &err);
    QApplication::restoreOverrideCursor();

    if (mBands.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("载入失败"), err);
        mBurstTable->setRowCount(0);
        return;
    }

    // 填充子条带/极化下拉
    mSwathCombo->blockSignals(true);
    mPolCombo->blockSignals(true);
    mSwathCombo->clear();
    QStringList swaths;
    for (const auto& b : mBands)
        if (!swaths.contains(b.swath)) swaths.append(b.swath);
    mSwathCombo->addItems(swaths);
    mSwathCombo->blockSignals(false);
    mPolCombo->blockSignals(false);

    onSwathPolChanged();
    mStatus->setText(QStringLiteral("已载入 %1 个波段, %2 个 burst (采集日期 %3)")
        .arg(mBands.size()).arg(mBands.first().bursts.size())
        .arg(mBands.first().date.isEmpty() ? QStringLiteral("未知") : mBands.first().date));
}

void BurstExtractDialog::onSwathPolChanged()
{
    const QString sw = mSwathCombo->currentText();
    mPolCombo->blockSignals(true);
    const QString prevPol = mPolCombo->currentText();
    mPolCombo->clear();
    QStringList pols;
    for (const auto& b : mBands)
        if (b.swath == sw && !pols.contains(b.pol)) pols.append(b.pol);
    mPolCombo->addItems(pols);
    if (pols.contains(prevPol)) mPolCombo->setCurrentText(prevPol);
    mPolCombo->blockSignals(false);

    const QString pol = mPolCombo->currentText();
    mBurstTable->setRowCount(0);
    for (const auto& b : mBands) {
        if (b.swath != sw || b.pol != pol) continue;
        mBurstTable->setRowCount(b.bursts.size());
        for (int i = 0; i < b.bursts.size(); ++i) {
            const BurstInfo& bi = b.bursts[i];

            auto* chk = new QTableWidgetItem;
            chk->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            chk->setCheckState(Qt::Checked);
            mBurstTable->setItem(i, 0, chk);

            mBurstTable->setItem(i, 1, new QTableWidgetItem(
                QStringLiteral("B%1").arg(bi.index + 1, 2, 10, QChar('0'))));
            mBurstTable->setItem(i, 2, new QTableWidgetItem(QString::number(bi.firstLine)));
            mBurstTable->setItem(i, 3, new QTableWidgetItem(QString::number(bi.lines)));
            mBurstTable->setItem(i, 4, new QTableWidgetItem(
                bi.samples > 0 ? QString::number(bi.samples) : QStringLiteral("(由栅格宽度确定)")));
            mBurstTable->setItem(i, 5, new QTableWidgetItem(
                bi.azimuthTime.isValid()
                    ? bi.azimuthTime.toString(Qt::ISODateWithMs) : QString()));
        }
        break;
    }
}

void BurstExtractDialog::selectAllBursts()
{
    for (int i = 0; i < mBurstTable->rowCount(); ++i)
        if (auto* it = mBurstTable->item(i, 0)) it->setCheckState(Qt::Checked);
}

void BurstExtractDialog::clearBurstSelection()
{
    for (int i = 0; i < mBurstTable->rowCount(); ++i)
        if (auto* it = mBurstTable->item(i, 0)) it->setCheckState(Qt::Unchecked);
}

QVector<int> BurstExtractDialog::checkedBurstIndices() const
{
    QVector<int> idx;
    for (int i = 0; i < mBurstTable->rowCount(); ++i)
        if (auto* it = mBurstTable->item(i, 0))
            if (it->checkState() == Qt::Checked) idx.append(i);
    return idx;
}

void BurstExtractDialog::setRunning(bool running)
{
    mRunning = running;
    mLoadBtn->setEnabled(!running);
    mRunBtn->setEnabled(!running);
    mSourceType->setEnabled(!running);
    mSwathCombo->setEnabled(!running);
    mPolCombo->setEnabled(!running);
    mBurstTable->setEnabled(!running);
}

void BurstExtractDialog::startExtract()
{
    if (mBands.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请先载入数据源"));
        return;
    }
    const QString sw = mSwathCombo->currentText();
    const QString pol = mPolCombo->currentText();
    const QString role = mRolePrefix->text().trimmed();
    const QString outDir = mOutputDir->text().trimmed();
    if (role.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("角色前缀不能为空"));
        return;
    }
    if (outDir.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请选择输出目录"));
        return;
    }
    const QVector<int> sel = checkedBurstIndices();
    if (sel.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("提示"), QStringLiteral("请至少选择一个 burst"));
        return;
    }

    // 找到当前波段 + 快照选中 burst + 配准上下文
    QString rasterPath;
    QString date;
    SarSensorInfo sensorInfo;
    QList<OrbitStateVector> orbitVectors;
    QString orbitDirection;
    QString source;
    double steeringRate = 0.0;
    QVector<BurstInfo> jobs;
    for (const auto& b : mBands) {
        if (b.swath == sw && b.pol == pol) {
            rasterPath = b.rasterPath;
            date = b.date;
            sensorInfo = b.sensorInfo;
            orbitVectors = b.orbitVectors;
            orbitDirection = b.orbitDirection;
            source = b.source;
            steeringRate = b.steeringRate;
            for (int i : sel) jobs.append(b.bursts[i]);
            break;
        }
    }
    if (rasterPath.isEmpty() || jobs.isEmpty()) return;

    const bool overwrite = mOverwrite->isChecked();

    setRunning(true);
    mStatus->setText(QStringLiteral("提取中... 0/%1").arg(jobs.size()));

    auto* self = this;
    QtConcurrent::run([self, rasterPath, jobs, outDir, role, sw, pol, date,
                       sensorInfo, orbitVectors, orbitDirection, source,
                       steeringRate, overwrite]() {
        int ok = 0;
        for (int i = 0; i < jobs.size(); ++i) {
            BurstView view;
            if (!view.open(rasterPath, jobs[i])) {
                qWarning() << "[BurstExtract] open failed for burst"
                           << (jobs[i].index + 1);
                QMetaObject::invokeMethod(self, [self, i, jobs]() {
                    self->mStatus->setText(QStringLiteral("提取中... %1/%2 (burst %3 打开失败)")
                        .arg(i + 1).arg(jobs.size()).arg(jobs[i].index + 1));
                }, Qt::QueuedConnection);
                continue;
            }
            BurstExtractor::Options opt;
            opt.overwrite = overwrite;
            opt.writeSidecar = true;
            opt.sensorInfo = &sensorInfo;
            opt.orbitVectors = &orbitVectors;
            opt.orbitDirection = orbitDirection;
            opt.source = source;
            opt.burstAbsoluteId = jobs[i].absoluteId;
            opt.azimuthSteeringRate = steeringRate;
            if (BurstExtractor::extract(view, outDir,
                    BurstExtractor::makeBaseName(role, sw, pol, jobs[i].index, date), opt))
                ++ok;
            view.close();
            QMetaObject::invokeMethod(self, [self, i, jobs]() {
                self->mStatus->setText(QStringLiteral("提取中... %1/%2")
                    .arg(i + 1).arg(jobs.size()));
            }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(self, [self, ok, jobs]() {
            self->mStatus->setText(QStringLiteral("完成: %1/%2 个 burst 已提取")
                .arg(ok).arg(jobs.size()));
            self->setRunning(false);
            QMessageBox::information(self, QStringLiteral("Burst 提取"),
                QStringLiteral("完成: %1/%2 个 burst 已提取到输出目录")
                    .arg(ok).arg(jobs.size()));
        }, Qt::QueuedConnection);
    });
}
