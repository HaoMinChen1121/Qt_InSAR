#include "ui/Dialogs/Registration/RegistrationDialog.h"
#include "domain/params/ProcessingParameters.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include "io/SarProductFactory.h"
#include "services/Registration/strategy/ProductDetector.h"

RegistrationDialog::RegistrationDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Sentinel-1 IW SLC 自动配准"));
    setMinimumWidth(600);
    auto* mainLayout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("选择同轨主辅影像，程序将自动匹配公共波段和 Burst，完成精配准并输出复数 SLC。"));
    intro->setWordWrap(true);
    mainLayout->addWidget(intro);
    auto* form1 = new QFormLayout;
    mainLayout->addLayout(form1);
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
    mMasterMeta->setWordWrap(true);
    mSlaveMeta->setWordWrap(true);
    mDemPath = new QLineEdit;
    mDemPath->setPlaceholderText(tr("可选，UTM 或经纬度 DEM，椭球高（米）"));
    QPushButton* demBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* demLayout = new QHBoxLayout;
    demLayout->addWidget(mDemPath, 1);
    demLayout->addWidget(demBrowse);
    form1->addRow(tr("地形校正DEM:"), demLayout);
    mOutputDir = new QLineEdit;
    QPushButton* dirBrowse = new QPushButton(tr("浏览..."));
    QHBoxLayout* dirLayout = new QHBoxLayout;
    dirLayout->addWidget(mOutputDir, 1);
    dirLayout->addWidget(dirBrowse);
    form1->addRow(tr("输出目录:"), dirLayout);
    mOutputPrefix = new QLineEdit("registered");
    form1->addRow(tr("文件前缀:"), mOutputPrefix);
    QDialogButtonBox* btnBox = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    btnBox->button(QDialogButtonBox::Ok)->setText(tr("保存设置"));
    connect(btnBox, &QDialogButtonBox::accepted, this, [this] {
        if (!refreshProduct(true) || !refreshProduct(false)) {
            QMessageBox::warning(this,tr("产品读取失败"),tr("请选择两幅有效的 Sentinel-1 IW SLC 产品。"));
            return;
        }
        accept();
    });
    connect(mMasterPath,&QLineEdit::editingFinished,this,[this]{ refreshProduct(true); });
    connect(mSlavePath,&QLineEdit::editingFinished,this,[this]{ refreshProduct(false); });
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(btnBox);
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

bool RegistrationDialog::refreshProduct(bool master)
{
    auto& p=mMetaHolder;
    const QString path=(master ? mMasterPath : mSlavePath)->text().trimmed();
    auto* label=master ? mMasterMeta : mSlaveMeta;
    QString& old=master ? p.masterProductPath : p.slaveProductPath;
    if (path.isEmpty()) {
        label->setText(tr("未选择"));
        return false;
    }
    QScopedPointer<ISarProduct> product(createSarProduct(path));
    if (!product || !product->open(path) || product->bands().isEmpty()
        || product->sensorInfo().productType!=SarProductType::SLC) {
        label->setText(tr("无法读取 SLC 产品"));
        return false;
    }
    const auto info=product->sensorInfo();
    const auto bands=product->bands();
    const auto mode=ProductDetector::detect(info,bands.first().burstCount);
    if (mode != ProductMode::TOPS_IW) {
        label->setText(tr("仅支持 Sentinel-1 IW SLC"));
        return false;
    }
    const QString name=QFileInfo(path).completeBaseName();
    if (master) {
        p.productMode=mode;
        p.masterRangeSpacing=info.rangeSpacing;
        p.masterAzimuthSpacing=info.azimuthSpacing;
        p.masterNearRange=info.nearRange;
        p.masterPrf=info.prf;
        p.wavelength=info.wavelength;
    }
    if (path!=old || (master ? p.masterOrbitVectors : p.slaveOrbitVectors).isEmpty()) {
        (master ? p.masterOrbitVectors : p.slaveOrbitVectors)=product->orbitStateVectors();
        (master ? p.masterDoppler : p.slaveDoppler)=product->dopplerCentroid();
        (master ? p.masterDisplayName : p.slaveDisplayName)=name;
        old=path;
    }
    label->setText(tr("%1，%2 个波段").arg(productModeName(mode)).arg(bands.size()));
    return true;
}

void RegistrationDialog::setParams(const RegistrationParams& p)
{
    mMetaHolder = p;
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

    mOutputDir->setText(p.outputDir);
    mOutputPrefix->setText(p.outputPrefix);
}

RegistrationParams RegistrationDialog::params() const
{
    RegistrationParams p = mMetaHolder;
    parameters::registration(p, {{"prefix", mOutputPrefix->text()},
                                  {"dem", mDemPath->text().trimmed()}});
    p.masterPath = mMasterPath->text();
    p.slavePath = mSlavePath->text();
    p.outputDir = mOutputDir->text();

    return p;
}
