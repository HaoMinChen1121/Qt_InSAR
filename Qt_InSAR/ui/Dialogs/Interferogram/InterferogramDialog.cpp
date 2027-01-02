#include "io/Terrain/TerrainProfileStore.h"
#include "domain/params/ProcessingParameters.h"
#include "ui/Dialogs/Interferogram/InterferogramDialog.h"
#include "io/SarProductFactory.h"

#include <gdal_priv.h>
#include <cpl_vsi.h>

#include <QVBoxLayout>
#include <QFormLayout>
#include <QTabWidget>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QScopedPointer>
#include <QLocale>
#include <QDomDocument>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QFileInfo>
#include <cmath>

InterferogramDialog::InterferogramDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("干涉处理参数"));
    setMinimumSize(600, 450);
    resize(760, 510);

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    QTabWidget* tabs = new QTabWidget;

    // ===== Tab 0: 输入 =====
    QWidget* tab0 = new QWidget;
    QFormLayout* f0 = new QFormLayout(tab0);
    mMasterQsar = new QLineEdit;
    QPushButton* masterBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* masterLayout = new QHBoxLayout;
    masterLayout->addWidget(mMasterQsar, 1); masterLayout->addWidget(masterBrowse);
    f0->addRow(tr("主影像(zip/SAFE/Burst):"), masterLayout);
    auto updateIncAngle = [this]() {
        QString path = mMasterQsar->text().trimmed();
        if (path.isEmpty()) {
            mCachedIncAngle = 0.0;
            mCachedWavelength = 0.0;
            mCachedNearRange = 0.0;
            mCachedRangeSpacing = 0.0;
            mCachedPrf = 0.0;
            mIncAngleLabel->setText(QStringLiteral("入射角: (未加载产品)"));
            mIncAngleLabel->setStyleSheet("color: #888;");
            return;
        }

        QScopedPointer<ISarProduct> prod(createSarProduct(path));
        if (prod && prod->open(path)) {
            SarSensorInfo si = prod->sensorInfo();
            mCachedIncAngle     = si.incidenceAngleMid;
            mCachedWavelength   = si.wavelength;
            mCachedNearRange    = si.nearRange;
            mCachedRangeSpacing = si.rangeSpacing;
            mCachedPrf          = si.prf;
        } else {
            mCachedIncAngle = 0.0;
        }

        if (mCachedIncAngle > 1.0) {
            mIncAngleLabel->setText(QStringLiteral("入射角: %1° (从产品读取)").arg(mCachedIncAngle, 0, 'f', 2));
            mIncAngleLabel->setStyleSheet("color: #27AE60; font-weight: bold;");
        } else {
            mIncAngleLabel->setText(QStringLiteral("入射角: (未从产品获取)"));
            mIncAngleLabel->setStyleSheet("color: #888;");
        }
    };

    connect(masterBrowse, &QPushButton::clicked, this, [this, updateIncAngle]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择主影像产品"),
            QString(), tr("Sentinel-1 (*.zip *.SAFE);;Burst 提取工件 (*.tif);;所有 (*.*)"));
        if (!f.isEmpty()) { mMasterQsar->setText(f); updateIncAngle(); }
    });
    connect(mMasterQsar, &QLineEdit::editingFinished, this, updateIncAngle);
    mSlaveQsar = new QLineEdit;
    QPushButton* slaveBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* slaveLayout = new QHBoxLayout;
    slaveLayout->addWidget(mSlaveQsar, 1); slaveLayout->addWidget(slaveBrowse);
    f0->addRow(tr("辅影像(.qsar):"), slaveLayout);
    connect(slaveBrowse, &QPushButton::clicked, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择辅影像QSAR"),
            QString(), tr("QSAR (*.qsar);;所有 (*.*)"));
        if (!f.isEmpty()) mSlaveQsar->setText(f);
    });
    tabs->addTab(tab0, tr("输入"));

    // ===== Tab 1: 干涉图 =====
    QWidget* tab1 = new QWidget;
    QFormLayout* f1 = new QFormLayout(tab1);
    mRangeLooks = new QSpinBox; mRangeLooks->setRange(1, 32); mRangeLooks->setValue(20);
    f1->addRow(tr("距离向多视比:"), mRangeLooks);
    mAzimuthLooks = new QSpinBox; mAzimuthLooks->setRange(1, 32); mAzimuthLooks->setValue(4);
    f1->addRow(tr("方位向多视比:"), mAzimuthLooks);
    mAzRampCorr = new QCheckBox(tr("[非 S1 IW] deburst 方位时间校正"));
    mAzRampCorr->setChecked(true);
    mAzRampCorr->setToolTip(tr("去除逐 burst 残余方位斜坡, 保证 burst 拼接处相位连续 (TOPSAR)"));
    f1->addWidget(mAzRampCorr);
    mPhaseAlign = new QCheckBox(tr("[非 S1 IW] IW 拼接相位一致性对齐"));
    mPhaseAlign->setChecked(true);
    mPhaseAlign->setToolTip(tr("合并产品中子条带重叠区鲁棒估计常数+线性相位差并校正, 消除边界相位台阶"));
    f1->addWidget(mPhaseAlign);
    mVisColor = new QCheckBox(tr("生成 HSV 彩色渲染 (默认展示)"));
    mVisColor->setChecked(true);
    mVisColor->setToolTip(tr("S1 IW 彩色 GeoTIFF 使用相位色相和相干性亮度"));
    f1->addWidget(mVisColor);
    tabs->addTab(tab1, tr("干涉图"));

    // ===== Tab 2: 去平地 =====
    QWidget* tab2 = new QWidget;
    QFormLayout* f2 = new QFormLayout(tab2);
    mEnableFlat = new QCheckBox(tr("启用去平地"));
    mEnableFlat->setChecked(true);
    mEnableFlat->setToolTip(tr("S1 IW 使用主辅轨道斜距差，在复数多视前补偿"));
    f2->addWidget(mEnableFlat);
    mIncAngleLabel = new QLabel(tr("入射角: (选择主产品后自动获取)"), this);
    f2->addWidget(mIncAngleLabel);
    tabs->addTab(tab2, tr("去平地"));

    // ===== Tab 3: 差分 =====
    QWidget* tab3 = new QWidget;
    QFormLayout* f3 = new QFormLayout(tab3);
    mEnableDiff = new QCheckBox(tr("启用差分 (DEM 地形相位去除)"));
    mEnableDiff->setChecked(false);
    f3->addWidget(mEnableDiff);
    f3->addRow(new QLabel(tr("S1 IW 差分需同时启用去平地。无 DEM 时仅作椭球定位。\n先在「DEM / DSM → 自动识别」核实高程基准、单位及改正格网。\n计算使用 WGS84 椭球高（米）。请勿仅凭 ASF 文件名判断高程基准。")));
    mDiffDemPath = new QLineEdit;
    QPushButton* demBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* demLayout = new QHBoxLayout;
    demLayout->addWidget(mDiffDemPath, 1); demLayout->addWidget(demBrowse);
    f3->addRow(tr("DEM文件:"), demLayout);
    connect(demBrowse, &QPushButton::clicked, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this, tr("选择DEM文件"),
            QString(), tr("DEM (*.tif *.tiff *.dem *.img);;所有 (*.*)"));
        if (!f.isEmpty()) mDiffDemPath->setText(f);
    });
    tabs->addTab(tab3, tr("差分"));

    // Output map geometry is independent of the radar multilook lattice.
    auto* gridTab = new QWidget;
    auto* form = new QFormLayout(gridTab);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* swathLayout = new QHBoxLayout;
    for (int i=0; i<3; ++i) {
        mSwaths[i] = new QCheckBox(QStringLiteral("IW%1").arg(i+1));
        mSwaths[i]->setChecked(true);
        swathLayout->addWidget(mSwaths[i]);
    }
    swathLayout->addWidget(new QLabel(tr("全选时处理所有匹配条带")));
    form->addRow(tr("S1 IW 子条带"), swathLayout);
    mGridMode = new QComboBox;
    mGridMode->addItem(tr("自动分带（跨带时使用局部横轴墨卡托）"), "auto");
    mGridMode->addItem(tr("局部横轴墨卡托"), "local");
    mGridMode->addItem(tr("手动指定投影 EPSG（米）"), "epsg");
    mGridMode->addItem(tr("继承参考 DEM 格网"), "dem");
    mGridMode->addItem(tr("继承 ASF 参考成果格网"), "asf");
    form->addRow(tr("地图输出方式"), mGridMode);

    mGridEpsg = new QSpinBox;
    mGridEpsg->setRange(0,999999);
    mGridEpsg->setSpecialValueText(tr("请输入 EPSG 代码"));
    form->addRow(tr("EPSG"), mGridEpsg);
    auto* demLabel = new QLabel;
    demLabel->setWordWrap(true);
    demLabel->setTextFormat(Qt::PlainText);
    form->addRow(tr("差分页 DEM"), demLabel);
    auto* refLayout = new QHBoxLayout;
    auto* browseReference = new QPushButton(tr("浏览…"));
    mGridReference = new QLineEdit;
    mGridReference->setPlaceholderText(tr("选择含空间参考的 ASF 成果 GeoTIFF"));
    refLayout->addWidget(mGridReference,1);
    refLayout->addWidget(browseReference);
    form->addRow(tr("ASF 参考成果"),refLayout);
    connect(browseReference,&QPushButton::clicked,this,[this]{
        const auto path = QFileDialog::getOpenFileName(this,tr("选择 ASF 参考成果"),{},
            tr("GeoTIFF (*.tif *.tiff);;所有文件 (*)"));
        if (!path.isEmpty()) mGridReference->setText(path);
    });
    auto* hint = new QLabel;
    hint->setWordWrap(true);
    form->addRow(hint);
    auto refresh = [=]{
        const auto mode = mGridMode->currentData().toString();
        const auto dem = mDiffDemPath->text().trimmed();
        mGridEpsg->setEnabled(mode=="epsg");
        mGridReference->setEnabled(mode=="asf");
        browseReference->setEnabled(mode=="asf");
        demLabel->setText(dem.isEmpty()?tr("未选择，请在「差分」页指定"):QFileInfo(dem).fileName());
        demLabel->setToolTip(dem);
        if (mode=="asf" || mode=="dem") {
            hint->setText((mode=="asf" ? tr("仅使用 ASF 成果的格网。地形高程仍来自「差分」页 DEM。")
                                       : tr("使用「差分」页 DEM 的格网与高程。"))+
                tr("地图输出保留参考影像的坐标系、仿射变换和行列数。参考范围之外的区域不会写入地图产品。"));
        } else if (mode=="epsg") {
            hint->setText(tr("指定以米为单位的投影坐标系。请确认其适用范围覆盖所选条带。"));
        } else {
            hint->setText(mode=="local" ? tr("以所选影像范围中心经线建立局部横轴墨卡托投影。")
                                        : tr("单带场景使用标准 UTM。跨带场景自动建立局部横轴墨卡托投影。"));
        }
    };
    connect(mGridMode,qOverload<int>(&QComboBox::currentIndexChanged),this,refresh);
    connect(mDiffDemPath,&QLineEdit::textChanged,this,refresh);
    refresh();
    tabs->addTab(gridTab,tr("输出格网"));

    // ===== 输出 =====
    QWidget* tab4 = new QWidget;
    QFormLayout* f4 = new QFormLayout(tab4);
    mOutputDir = new QLineEdit;
    QPushButton* outDirBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* outDirLayout = new QHBoxLayout;
    outDirLayout->addWidget(mOutputDir, 1); outDirLayout->addWidget(outDirBrowse);
    f4->addRow(tr("输出目录:"), outDirLayout);
    connect(outDirBrowse, &QPushButton::clicked, this, [this]() {
        QString d = QFileDialog::getExistingDirectory(this, tr("选择输出目录"));
        if (!d.isEmpty()) mOutputDir->setText(d);
    });
    mOutputPrefix = new QLineEdit("interferogram");
    f4->addRow(tr("文件前缀:"), mOutputPrefix);
    mAutoLoad = new QCheckBox(tr("完成后自动加载可见图层"));
    mAutoLoad->setChecked(true);
    f4->addWidget(mAutoLoad);
    mLegacyPerIw = new QCheckBox(tr("[非 S1 IW] 保留逐子条带中间输出 (兼容旧流程)"));
    mLegacyPerIw->setChecked(false);
    mLegacyPerIw->setToolTip(tr("从合并产品按列切片生成 legacy_iw/ 下的逐 IW flat/diff (边缘缺重叠列)"));
    f4->addWidget(mLegacyPerIw);
    tabs->addTab(tab4, tr("输出"));

    mainLayout->addWidget(tabs);
    QDialogButtonBox* btnBox = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(btnBox, &QDialogButtonBox::accepted, this, [=]{
        auto warn = [=](QWidget* page, const QString& message){
            tabs->setCurrentWidget(page);
            QMessageBox::warning(this,tr("干涉处理参数"),message);
        };
        if (!mSwaths[0]->isChecked() && !mSwaths[1]->isChecked() && !mSwaths[2]->isChecked())
            return warn(gridTab,tr("请至少选择一个子条带。"));
        const auto mode = mGridMode->currentData().toString();
        if (mode=="epsg") {
            OGRSpatialReference crs;
            if (!mGridEpsg->value() || crs.importFromEPSG(mGridEpsg->value())!=OGRERR_NONE ||
                !crs.IsProjected() || std::abs(crs.GetLinearUnits()-1.)>1e-9)
                return warn(gridTab,tr("请输入以米为单位的有效投影 EPSG 代码。"));
        }
        if (mode=="asf" && !QFileInfo(mGridReference->text().trimmed()).isFile())
            return warn(gridTab,tr("请选择存在的 ASF 参考成果 GeoTIFF。"));
        if (mode=="dem" && !QFileInfo(mDiffDemPath->text().trimmed()).isFile())
            return warn(tab3,tr("继承参考 DEM 格网需要指定 DEM 文件。"));
        accept();
    });
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(btnBox);
}

void InterferogramDialog::setParams(const InterferogramParams& p)
{
    mInitial = p;
    mGridMode->setCurrentIndex(qMax(0,mGridMode->findData(p.gridMode)));
    mGridEpsg->setValue(p.gridEpsg);
    mGridReference->setText(p.gridReference);
    for (auto* swath : mSwaths)
        swath->setChecked(p.gridSwaths.isEmpty() || p.gridSwaths.contains(swath->text()));
    mCachedIncAngle     = p.incidenceAngle;
    mCachedWavelength   = p.wavelength;
    mCachedNearRange    = p.nearRange;
    mCachedRangeSpacing = p.rangeSpacing;
    mCachedPrf          = p.prf;

    mMasterQsar->setText(p.masterQsarPath);
    mSlaveQsar->setText(p.slaveQsarPath);
    mRangeLooks->setValue(p.rangeLooks);
    mAzimuthLooks->setValue(p.azimuthLooks);
    mAzRampCorr->setChecked(p.enableAzimuthRampCorrection);
    mPhaseAlign->setChecked(p.phaseAlign);
    mVisColor->setChecked(p.enableVisualization);
    mEnableFlat->setChecked(p.enableFlatEarth);
    mDiffDemPath->setText(p.demPath);
    mEnableDiff->setChecked(p.enableDifferential);
    mOutputDir->setText(p.outputDir);
    mOutputPrefix->setText(p.outputPrefix);
    mLegacyPerIw->setChecked(p.legacyPerIwOutputs);
    mAutoLoad->setChecked(p.autoLoadToCanvas);

    // 入射角显示由 updateIncAngle 回调处理 (editingFinished / browse)
    if (p.masterQsarPath.isEmpty())
        mIncAngleLabel->setText(QStringLiteral("入射角: (未加载产品)"));
    // 非空时 mMasterQsar->setText 会触发 editingFinished → updateIncAngle
}

InterferogramParams InterferogramDialog::params() const
{
    auto p = mInitial;
    p.gridMode = mGridMode->currentData().toString();
    p.gridEpsg = mGridEpsg->value();
    p.gridReference = mGridReference->text().trimmed();
    p.gridSwaths.clear();
    for (auto* swath : mSwaths)
        if (swath->isChecked()) p.gridSwaths.append(swath->text());
    if (p.gridSwaths.size()==3) p.gridSwaths.clear();
    p.masterQsarPath = mMasterQsar->text();
    p.slaveQsarPath = mSlaveQsar->text();
    parameters::multilook(p, {{"range", mRangeLooks->value()}, {"azimuth", mAzimuthLooks->value()}});
    p.enableAzimuthRampCorrection = mAzRampCorr->isChecked();
    p.phaseAlign = mPhaseAlign->isChecked();
    p.enableVisualization = mVisColor->isChecked();
    p.enableFlatEarth = mEnableFlat->isChecked();
    p.demPath = mDiffDemPath->text().trimmed();
    if (p.demPath != mInitial.demPath) {
        p.terrainProfile = TerrainProfile{};
        terrain::ProfileStore::load(p.demPath,p.terrainProfile);
    }
    p.enableDifferential = mEnableDiff->isChecked();
    p.incidenceAngle = mCachedIncAngle;
    p.wavelength     = mCachedWavelength;
    p.nearRange      = mCachedNearRange;
    p.rangeSpacing   = mCachedRangeSpacing;
    p.prf            = mCachedPrf;
    p.outputDir = mOutputDir->text();
    p.outputPrefix = mOutputPrefix->text();
    p.legacyPerIwOutputs = mLegacyPerIw->isChecked();
    p.autoLoadToCanvas = mAutoLoad->isChecked();
    return p;
}
