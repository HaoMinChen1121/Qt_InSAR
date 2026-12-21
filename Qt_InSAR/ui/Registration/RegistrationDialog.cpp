#include "RegistrationDialog.h"
#include "services/registration/strategy/StrategyFactory.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QTabWidget>
#include <QGroupBox>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFrame>
#include <QMessageBox>
#include "dataaccess/SarProductFactory.h"
#include "services/registration/strategy/ProductDetector.h"
#include "services/registration/steps/TopsMath.h"

RegistrationDialog::RegistrationDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("影像配准参数"));
    setMinimumSize(640, 560);

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    QTabWidget* tabs = new QTabWidget(this);

    // ===== Tab 1: 主辅影像 =====
    QWidget* tab1 = new QWidget;
    QFormLayout* form1 = new QFormLayout(tab1);
    mMasterPath = new QLineEdit;
    mSlavePath = new QLineEdit;
    QPushButton* masterBrowse = new QPushButton(tr("浏览..."));
    QPushButton* slaveBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* masterLayout = new QHBoxLayout;
    masterLayout->addWidget(mMasterPath, 1);
    masterLayout->addWidget(masterBrowse);
    QHBoxLayout* slaveLayout = new QHBoxLayout;
    slaveLayout->addWidget(mSlavePath, 1);
    slaveLayout->addWidget(slaveBrowse);
    form1->addRow(tr("主影像:"), masterLayout);
    form1->addRow(tr("辅影像:"), slaveLayout);
    mMasterMeta = new QLabel(tr("未加载"));
    mSlaveMeta = new QLabel(tr("未加载"));
    form1->addRow(tr("主影像信息:"), mMasterMeta);
    form1->addRow(tr("辅影像信息:"), mSlaveMeta);
    tabs->addTab(tab1, tr("主辅影像"));

    // ===== Tab 2: 配准策略 =====
    QWidget* tab2 = new QWidget;
    QVBoxLayout* layout2 = new QVBoxLayout(tab2);

    // ── 产品模式 (自动识别, 只读) ──
    mProductModeLabel = new QLabel(tr("未检测"));
    mProductModeLabel->setStyleSheet("font-weight: bold;");
    layout2->addWidget(mProductModeLabel);

    // ── 处理等级 ──
    QGroupBox* levelGroup = new QGroupBox(tr("处理等级"));
    QHBoxLayout* levelLayout = new QHBoxLayout(levelGroup);
    mLevelGroup = new QButtonGroup(this);
    mLevelGroup->setExclusive(true);
    mFastBtn = new QRadioButton(tr("◇ 快速\n   跳过精配准/ESD"));
    mStandardBtn = new QRadioButton(tr("★ 标准 (推荐)\n   完整流程"));
    mHighBtn = new QRadioButton(tr("◆ 高精度\n   加密控制点"));
    mLevelGroup->addButton(mFastBtn, static_cast<int>(ProcessingLevel::Fast));
    mLevelGroup->addButton(mStandardBtn, static_cast<int>(ProcessingLevel::Standard));
    mLevelGroup->addButton(mHighBtn, static_cast<int>(ProcessingLevel::High));
    mStandardBtn->setChecked(true);
    levelLayout->addWidget(mFastBtn);
    levelLayout->addWidget(mStandardBtn);
    levelLayout->addWidget(mHighBtn);
    layout2->addWidget(levelGroup);

    // ── 策略解释 (只读, 随等级/引擎联动) ──
    mStrategySummary = new QLabel;
    mStrategySummary->setWordWrap(true);
    mStrategySummary->setStyleSheet(
        "background: #f4f4f4; border: 1px solid #ddd; padding: 6px;");
    layout2->addWidget(mStrategySummary);

    // ── 粗配准引擎覆盖 ──
    QFormLayout* form2 = new QFormLayout;
    mCoarseEngineCombo = new QComboBox;
    mCoarseEngineCombo->addItem(tr("策略默认 (推荐)"), -1);
    mCoarseEngineCombo->addItem(QStringLiteral("FFT 幅度"), static_cast<int>(CorrelationMethod::FFT_AMPLITUDE));
    mCoarseEngineCombo->addItem(QStringLiteral("NCC"), static_cast<int>(CorrelationMethod::NCC));
    form2->addRow(tr("粗配准引擎:"), mCoarseEngineCombo);

    // ── 参数 (当前等级) ──
    mCoarseWindow = new QSpinBox;
    mCoarseWindow->setRange(32, 512);
    form2->addRow(tr("粗窗口:"), mCoarseWindow);

    mSearchWindow = new QSpinBox;
    mSearchWindow->setRange(8, 512);
    mSearchWindow->setPrefix(QStringLiteral("±"));
    form2->addRow(tr("NCC搜索半径:"), mSearchWindow);

    mFineWindow = new QSpinBox;
    mFineWindow->setRange(64, 512);
    form2->addRow(tr("精配准窗口:"), mFineWindow);

    mOffsetPerBurst = new QSpinBox;
    mOffsetPerBurst->setRange(4, 128);
    form2->addRow(tr("控制点数(每burst):"), mOffsetPerBurst);

    mCorrThreshold = new QDoubleSpinBox;
    mCorrThreshold->setRange(0.0, 1.0);
    mCorrThreshold->setSingleStep(0.05);
    form2->addRow(tr("相关性阈值:"), mCorrThreshold);

    mPolyDegree = new QComboBox;
    mPolyDegree->addItem(QStringLiteral("1 (常数)"), 1);
    mPolyDegree->addItem(QStringLiteral("2 (方位线性)"), 2);
    mPolyDegree->addItem(QStringLiteral("3 (含距离耦合)"), 3);
    form2->addRow(tr("方位多项式阶数:"), mPolyDegree);

    layout2->addLayout(form2);
    layout2->addStretch();
    tabs->addTab(tab2, tr("配准策略"));

    // ===== Tab 3: 重采样 =====
    QWidget* tab3 = new QWidget;
    QFormLayout* form3 = new QFormLayout(tab3);
    mResamplingMethod = new QComboBox;
    mResamplingMethod->addItem("Sinc", "Sinc");
    mResamplingMethod->addItem(tr("双线性"), "Bilinear");
    mResamplingMethod->addItem(tr("双三次"), "Bicubic");
    form3->addRow(tr("重采样方法:"), mResamplingMethod);
    mSincWindow = new QSpinBox;
    mSincWindow->setRange(4, 64);
    mSincWindow->setValue(8);
    form3->addRow(tr("Sinc 窗半径:"), mSincWindow);
    mSincBeta = new QDoubleSpinBox;
    mSincBeta->setRange(1.0, 10.0);
    mSincBeta->setSingleStep(0.5);
    mSincBeta->setValue(2.5);
    form3->addRow(tr("Kaiser \xce\xb2:"), mSincBeta);
    // 地形校正 DEM (地形引起的距离偏移修正, 山区配准精度关键)
    mDemPath = new QLineEdit;
    mDemPath->setPlaceholderText(tr("可选 — 地形校正配准用 DEM (GeoTIFF)"));
    QPushButton* demBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* demLayout = new QHBoxLayout;
    demLayout->addWidget(mDemPath, 1);
    demLayout->addWidget(demBrowse);
    form3->addRow(tr("地形校正DEM:"), demLayout);
    tabs->addTab(tab3, tr("重采样"));

    // ===== Tab 4: 输出 =====
    QWidget* tab4 = new QWidget;
    QFormLayout* form4 = new QFormLayout(tab4);
    mOutputDir = new QLineEdit;
    QPushButton* dirBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* dirLayout = new QHBoxLayout;
    dirLayout->addWidget(mOutputDir, 1);
    dirLayout->addWidget(dirBrowse);
    form4->addRow(tr("输出目录:"), dirLayout);
    mOutputPrefix = new QLineEdit("registered");
    form4->addRow(tr("文件前缀:"), mOutputPrefix);
    mEstimateBaseline = new QCheckBox(tr("配准前估算基线"));
    mEstimateBaseline->setChecked(true);
    form4->addRow(mEstimateBaseline);
    tabs->addTab(tab4, tr("输出"));

    mainLayout->addWidget(tabs);

    QDialogButtonBox* btnBox = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(btnBox, &QDialogButtonBox::accepted, this, [this] {
        if (!refreshProduct(true) || !refreshProduct(false)) {
            QMessageBox::warning(this,tr("产品读取失败"),tr("请检查主辅产品路径及 SLC 元数据。"));
            return;
        }
        accept();
    });
    connect(mMasterPath,&QLineEdit::editingFinished,this,[this]{ refreshProduct(true); });
    connect(mSlavePath,&QLineEdit::editingFinished,this,[this]{ refreshProduct(false); });
    connect(mOffsetPerBurst,QOverload<int>::of(&QSpinBox::valueChanged),this,[this]{ updateStrategyView(); });
    connect(mPolyDegree,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this]{ updateStrategyView(); });
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(btnBox);

    // 等级/引擎切换联动
    connect(mLevelGroup, QOverload<int>::of(&QButtonGroup::idClicked),
            this, &RegistrationDialog::onLevelChanged);
    connect(mCoarseEngineCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { updateStrategyView(); });

    connect(masterBrowse, &QPushButton::clicked, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择主影像"));
        if (!f.isEmpty()) { mMasterPath->setText(f); refreshProduct(true); }
    });
    connect(slaveBrowse, &QPushButton::clicked, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择辅影像"));
        if (!f.isEmpty()) { mSlavePath->setText(f); refreshProduct(false); }
    });
    connect(dirBrowse, &QPushButton::clicked, this, [this]() {
        QString d = QFileDialog::getExistingDirectory(this, tr("选择输出目录"));
        if (!d.isEmpty()) mOutputDir->setText(d);
    });
    connect(demBrowse, &QPushButton::clicked, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择地形校正 DEM"),
            QString(), tr("GeoTIFF (*.tif *.tiff);;所有文件 (*.*)"));
        if (!f.isEmpty()) mDemPath->setText(f);
    });
}

// ── 等级切换: 保存当前等级参数 → 加载新等级 (每等级独立, 不互相覆盖) ──
void RegistrationDialog::onLevelChanged(int levelIdx)
{
    saveCurrentProfile();
    mActiveLevel = static_cast<ProcessingLevel>(levelIdx);
    loadProfile(mActiveLevel);
    updateStrategyView();
}

void RegistrationDialog::saveCurrentProfile() const
{
    RegistrationProfileParams& prof =
        mMetaHolder.profiles[static_cast<int>(mActiveLevel)];
    prof.coarseWindowSize = mCoarseWindow->value();
    prof.coarseSearchWindow = mSearchWindow->value();
    prof.fineWindowSize = mFineWindow->value();
    prof.offsetPerBurst = mOffsetPerBurst->value();
    prof.correlationThreshold = mCorrThreshold->value();
    prof.polynomialDegree = mPolyDegree->currentData().toInt();
}

void RegistrationDialog::loadProfile(ProcessingLevel level)
{
    const RegistrationProfileParams& prof =
        mMetaHolder.profiles[static_cast<int>(level)];
    mCoarseWindow->setValue(prof.coarseWindowSize);
    mSearchWindow->setValue(prof.coarseSearchWindow);
    mFineWindow->setValue(prof.fineWindowSize);
    mOffsetPerBurst->setValue(prof.offsetPerBurst);
    mCorrThreshold->setValue(prof.correlationThreshold);
    int idx = mPolyDegree->findData(prof.polynomialDegree);
    if (idx >= 0) mPolyDegree->setCurrentIndex(idx);
}

// ── 策略解释 (随产品模式/等级/引擎覆盖联动) ──
bool RegistrationDialog::refreshProduct(bool master)
{
    auto& p=mMetaHolder;
    const QString path=(master ? mMasterPath : mSlavePath)->text().trimmed();
    auto* label=master ? mMasterMeta : mSlaveMeta;
    QString& old=master ? p.masterProductPath : p.slaveProductPath;
    if (path==old && (!master || p.productMode!=ProductMode::GENERIC || path.isEmpty()))
        return true;
    if (path.isEmpty()) {
        label->setText(tr("未选择"));
        updateStrategyView();
        return old.isEmpty();
    }
    QScopedPointer<ISarProduct> product(createSarProduct(path));
    if (!product || !product->open(path) || product->bands().isEmpty()
        || product->sensorInfo().productType!=SarProductType::SLC) {
        label->setText(tr("无法读取 SLC 产品"));
        updateStrategyView();
        return false;
    }
    const auto info=product->sensorInfo();
    const auto bands=product->bands();
    const auto mode=ProductDetector::detect(info,bands.first().burstCount);
    const QString name=QFileInfo(path).completeBaseName();
    if (master) {
        p.productMode=mode;
        p.masterRangeSpacing=info.rangeSpacing;
        p.masterAzimuthSpacing=info.azimuthSpacing;
        p.masterNearRange=info.nearRange;
        p.masterPrf=info.prf;
        p.wavelength=info.wavelength;
    }
    if (path!=old) {
        (master ? p.masterOrbitVectors : p.slaveOrbitVectors)=product->orbitStateVectors();
        (master ? p.masterDoppler : p.slaveDoppler)=product->dopplerCentroid();
        (master ? p.masterDisplayName : p.slaveDisplayName)=name;
        old=path;
    }
    label->setText(tr("%1，%2 个波段").arg(productModeName(mode)).arg(bands.size()));
    updateStrategyView();
    return true;
}

void RegistrationDialog::updateStrategyView()
{
    const auto mode=mMetaHolder.productMode;
    const bool ready=!mMasterPath->text().trimmed().isEmpty()
        && mMasterPath->text().trimmed()==mMetaHolder.masterProductPath;
    const auto strat=StrategyFactory::create(mode,mActiveLevel);
    const bool topsMode=ready && strat.offsetModel==OffsetModelKind::TOPS;
    const int eng=mCoarseEngineCombo->currentData().toInt();
    const auto method=eng<0 ? strat.coarseCorr : static_cast<CorrelationMethod>(eng);
    mCoarseEngineCombo->setEnabled(!topsMode);
    mCoarseWindow->setEnabled(!topsMode);
    mSearchWindow->setEnabled(!topsMode && (!ready || method==CorrelationMethod::NCC));
    mFineWindow->setEnabled(strat.useFine);
    mCorrThreshold->setEnabled(!topsMode || strat.useFine);
    mPolyDegree->setEnabled(!topsMode);
    mResamplingMethod->setEnabled(!topsMode);
    if (topsMode) mResamplingMethod->setCurrentIndex(0);
    if (!ready) {
        mProductModeLabel->setText(tr("产品模式待确认"));
        mStrategySummary->setText(tr("请先在主辅影像页选择主产品。当前仅编辑等级预设。"));
        return;
    }
    mProductModeLabel->setText(tr("产品模式  %1").arg(productModeName(mode)));
    if (topsMode) {
        const auto grid=tops::grid(mOffsetPerBurst->value());
        QString text=tr("轨道几何定位，可选 DEM。每个 Burst 计划 %1 × %2 = %3 个控制点。")
            .arg(grid.cols).arg(grid.rows).arg(grid.cols*grid.rows);
        text+=strat.useFine
            ? tr("\n二维幅度 ZNCC 精化，距离 ±6、方位 ±4 像素。\n多 Burst 尝试 ESD，观测不足时保留已有偏移。")
            : tr("\n快速预览，跳过相关精化和 ESD。");
        mStrategySummary->setText(text+tr("\n复数 Sinc 重采样，灰色参数不参与 TOPS 计算。"));
    } else {
        mStrategySummary->setText(tr("粗配准  %1\n精配准  %2\n控制点  %3    方位模型参数数目  %4\n%5")
            .arg(correlationMethodName(method))
            .arg(strat.useFine ? correlationMethodName(strat.fineCorr) : tr("关闭"))
            .arg(mOffsetPerBurst->value()).arg(mPolyDegree->currentData().toInt()).arg(strat.note));
    }
}

// ── setParams / params ──

void RegistrationDialog::setParams(const RegistrationParams& p)
{
    mMetaHolder = p;
    mActiveLevel = p.level;

    mMasterPath->setText(p.masterProductPath.isEmpty()?p.masterPath:p.masterProductPath);
    mSlavePath->setText(p.slaveProductPath.isEmpty()?p.slavePath:p.slaveProductPath);
    mDemPath->setText(p.demPath);

    auto metaText = [&p](bool isMaster) -> QString {
        const QString& displayName = isMaster ? p.masterDisplayName : p.slaveDisplayName;
        const QString& prodPath = isMaster ? p.masterProductPath : p.slaveProductPath;
        if (prodPath.isEmpty()) return QStringLiteral("未加载");
        const auto& orbits = isMaster ? p.masterOrbitVectors : p.slaveOrbitVectors;
        QString extra = orbits.isEmpty()
            ? QStringLiteral(" (无轨道数据)")
            : QStringLiteral(" (%1轨道点)").arg(orbits.size());
        return (displayName.isEmpty() ? QStringLiteral("已选择") : displayName) + extra;
    };
    mMasterMeta->setText(QStringLiteral("主: %1").arg(metaText(true)));
    mSlaveMeta->setText(QStringLiteral("辅: %1").arg(metaText(false)));

    // 等级
    QAbstractButton* lvlBtn = mLevelGroup->button(static_cast<int>(p.level));
    if (lvlBtn) lvlBtn->setChecked(true);

    // 引擎覆盖
    int engIdx = mCoarseEngineCombo->findData(
        p.coarseCorrOverride.has_value()
            ? static_cast<int>(p.coarseCorrOverride.value()) : -1);
    if (engIdx >= 0) mCoarseEngineCombo->setCurrentIndex(engIdx);
    else mCoarseEngineCombo->setCurrentIndex(0);

    loadProfile(p.level);

    // 重采样
    int idx = mResamplingMethod->findData(p.resamplingMethod);
    if (idx >= 0) mResamplingMethod->setCurrentIndex(idx);
    mSincWindow->setValue(p.sincWindowSize);
    mSincBeta->setValue(p.sincBeta);

    // 输出
    mOutputDir->setText(p.outputDir);
    mOutputPrefix->setText(p.outputPrefix);
    mEstimateBaseline->setChecked(p.estimateBaseline);

    refreshProduct(true);
    refreshProduct(false);
    updateStrategyView();
}

RegistrationParams RegistrationDialog::params() const
{
    saveCurrentProfile();
    RegistrationParams p = mMetaHolder;
    p.level = mActiveLevel;

    p.masterPath = mMasterPath->text();
    p.slavePath = mSlavePath->text();
    p.demPath = mDemPath->text().trimmed();

    // 引擎覆盖
    int engData = mCoarseEngineCombo->currentData().toInt();
    if (mCoarseEngineCombo->isEnabled() && engData >= 0)
        p.coarseCorrOverride = static_cast<CorrelationMethod>(engData);
    else
        p.coarseCorrOverride.reset();

    // 扁平参数 ← 当前等级 (管线读取)
    const auto& prof = p.profiles[static_cast<int>(p.level)];
    p.coarseWindowSize = prof.coarseWindowSize;
    p.coarseSearchWindow = prof.coarseSearchWindow;
    p.fineWindowSize = prof.fineWindowSize;
    p.offsetPerBurst = prof.offsetPerBurst;
    p.correlationThreshold = prof.correlationThreshold;
    p.polynomialDegree = prof.polynomialDegree;

    // 重采样
    p.resamplingMethod = mResamplingMethod->currentData().toString();
    p.sincWindowSize = mSincWindow->value();
    p.sincBeta = mSincBeta->value();

    // 输出
    p.outputDir = mOutputDir->text();
    p.outputPrefix = mOutputPrefix->text();
    p.estimateBaseline = mEstimateBaseline->isChecked();

    return p;
}
