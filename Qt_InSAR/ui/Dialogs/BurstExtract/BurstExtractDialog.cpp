#include "ui/Dialogs/BurstExtract/BurstExtractDialog.h"
#include "io/SarProductFactory.h"
#include "sensors/Sentinel1/BurstLocator.h"
#include "sensors/Sentinel1/BurstView.h"
#include "sensors/Sentinel1/BurstExtractor.h"
#include "io/QSAR/QsarIO.h"

#include <QGraphicsView>
#include <QGraphicsPolygonItem>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QWheelEvent>
#include <QScrollBar>
#include <atomic>
#include <QVBoxLayout>
class BurstMap final:public QGraphicsView {
public:
    std::function<void(int)> clicked;
    BurstMap(){setScene(new QGraphicsScene(this));setRenderHint(QPainter::Antialiasing);
        setDragMode(ScrollHandDrag);setTransformationAnchor(AnchorUnderMouse);
        setBackgroundBrush(QColor("#eef3f6"));setMinimumWidth(310);}
    void wheelEvent(QWheelEvent* e)override{
        double k=e->angleDelta().y()>0?1.2:1./1.2;scale(k,k);e->accept();
    }
    void mousePressEvent(QMouseEvent* e)override{
        auto item=itemAt(e->pos());
        if(e->button()==Qt::LeftButton&&item&&item->data(0).isValid()){
            clicked(item->data(0).toInt());e->accept();return;}
        QGraphicsView::mousePressEvent(e);
    }
};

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
    resize(1140, 700);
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
        mSourceType->addItem(QStringLiteral("Sentinel-1 SAFE ZIP"));
        mSourceType->addItem(QStringLiteral("registered QSAR 产品 (.qsar)"));
        mSourceType->addItems({"Sentinel-1 .SAFE 目录","单张 measurement TIFF + annotation XML"});
        fSrc->addRow(QStringLiteral("源类型"), mSourceType);

        auto* hPath = new QHBoxLayout;
        mSourcePath = new QLineEdit;
        mSourcePath->setPlaceholderText("单 TIFF 可选 measurement 中的一张原始影像，自动匹配 annotation");
        connect(mSourceType,qOverload<int>(&QComboBox::currentIndexChanged),this,[this]{
            mSourcePath->clear();mBands.clear();mBurstTable->setRowCount(0);
            map->scene()->clear();estimate->clear();mStatus->setText("请选择数据源");
        });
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
        auto split=new QHBoxLayout;
        auto spatial=new BurstMap;map=spatial;
        spatial->clicked=[this](int row){
            auto* it=mBurstTable->item(row,0);if(!it)return;
            auto keys=QApplication::keyboardModifiers();
            int anchor=mBurstTable->currentRow();
            if(keys.testFlag(Qt::ShiftModifier)&&anchor>=0){
                for(int j=qMin(anchor,row);j<=qMax(anchor,row);++j)mBurstTable->item(j,0)->setCheckState(Qt::Checked);
            }else if(keys.testFlag(Qt::ControlModifier))it->setCheckState(it->checkState()==Qt::Checked?Qt::Unchecked:Qt::Checked);
            else{clearBurstSelection();it->setCheckState(Qt::Checked);}
            mBurstTable->setCurrentCell(row,1);mBurstTable->scrollToItem(it);
        };
        split->addWidget(mBurstTable,3);split->addWidget(map,2);vBand->addLayout(split,1);
        auto fit=new QPushButton("覆盖全景");
        connect(fit,&QPushButton::clicked,this,[this]{map->fitInView(map->sceneRect(),Qt::KeepAspectRatio);});
        hBand->addWidget(fit);
        estimate=new QLabel;vBand->addWidget(estimate);
        vBand->addWidget(new QLabel("黄色为已选 · 单击单选 / Ctrl 切换 / Shift 连选 · 滚轮缩放，拖动空白平移"));
        connect(mBurstTable,&QTableWidget::itemChanged,this,[this]{syncMap();});
        connect(mBurstTable,&QTableWidget::currentCellChanged,this,[this]{syncMap();});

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
        mAutoLoad = new QCheckBox(QStringLiteral("完成后自动加载幅度与掩膜"));
        mAutoLoad->setChecked(true);fOut->addRow(QString(), mAutoLoad);
        auto compare=new QPushButton("选择对照 burst.qsar");
        auto ref=new QLineEdit;ref->setObjectName("crossCheck");
        ref->setReadOnly(true);ref->setClearButtonEnabled(true);
        connect(compare,&QPushButton::clicked,this,[this,ref]{
            ref->setText(QFileDialog::getOpenFileName(this,"选择另一来源产品，取消则清空",{},"Burst (burst.qsar)"));
        });
        fOut->addRow(compare,ref);
        fOut->addRow(new QLabel("连续多选自动生成子集，间隔多选仅联合预览。可选 SAFE ↔ 单 TIFF 逐像元对照。"));
        v1->addWidget(grpOut);

        auto* grpInfo = new QGroupBox(QStringLiteral("说明"));
        auto* vInfo = new QVBoxLayout(grpInfo);
        auto* lblInfo = new QLabel(
            QStringLiteral("输出: {输出目录}/S1_影像组/00_BURST_v001/{角色}_{采集日期}_{子条带}_{极化}_B{NN}.tif (CFloat32 复数) + 同名 .json 元数据\n"
                           "例: Master_20211118_IW2_VV_B05.tif (日期未知时省略日期段)\n"
                           "源产品全程只读, 不做任何修改; 每次输出新目录，保留原成果。含 burst.qsar、质量报告、幅度、有效掩膜及可用的覆盖多边形。"));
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
    if(mSourceType->currentIndex()==2)path=QFileDialog::getExistingDirectory(this,"选择 .SAFE 目录");
    else if(mSourceType->currentIndex()==3)path=QFileDialog::getOpenFileName(this,"选择单张 Sentinel-1 IW SLC",{},"TIFF (*.tif *.tiff)");
    else if (mSourceType->currentIndex() == 0) {
        path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 Sentinel-1 SAFE"),
            QString(), QStringLiteral("SAFE (*.zip);;所有文件 (*.*)"));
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
        if(ann.burstList.size()!=bursts.size()||ann.identity.productType!="SLC")continue;
        lb.ann=ann;
        for(int j=0;j<bursts.size();++j){
            const auto& timing=ann.burstList[j];
            lb.bursts[j].absoluteId=timing.burstIdAbsolute;
            lb.bursts[j].azimuthTime=timing.azimuthTime;
            lb.bursts[j].sensingTime=timing.sensingTime;
            lb.bursts[j].byteOffset=timing.byteOffset;
            lb.bursts[j].azimuthAnxTime=timing.azimuthAnxTime;
        }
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
    if(qsar.productType!="RegisteredSLC"){*err="仅接受 RegisteredSLC 配准产品";return {};}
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
        if(b.height>0&&!BurstLocator::validate(bursts,b.height).isEmpty())continue;
        LoadedBand lb;
        lb.swath = b.subSwath;
        lb.pol = b.polarization;
        lb.rasterPath = b.file;
        lb.date = date;
        lb.bursts = bursts;
        for(auto& i:lb.bursts)i.samples=b.width;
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
    QString err;
    mBands.clear();map->scene()->clear();estimate->clear();
    loadedPath=path;loadedType=mSourceType->currentIndex();
    try{
        if(loadedType==3){
            QFileInfo fi(path);auto stem=fi.completeBaseName()+".xml";
            QString xml=fi.dir().filePath(stem);
            if(!QFileInfo::exists(xml))xml=fi.dir().absoluteFilePath("../annotation/"+stem);
            if(!QFileInfo::exists(xml))xml=QFileDialog::getOpenFileName(this,"请选择该 TIFF 的 annotation XML",fi.absolutePath(),"Annotation (*.xml)");
            if(!xml.isEmpty()&&!fi.completeBaseName().startsWith("s1",Qt::CaseInsensitive)&&
               QMessageBox::question(this,"核实配对",QString("请确认 TIFF 与 XML 属于同一景、条带和极化。\n%1\n%2").arg(path,xml))!=QMessageBox::Yes)xml.clear();
            if(xml.isEmpty()){mBurstTable->setRowCount(0);return;}
            mBands.append(burstpack::single(path,xml));
        }else mBands=loadedType==1?loadFromQsar(path,&err):loadFromSafe(path,&err);
    }catch(const std::exception& e){err=QString::fromUtf8(e.what());}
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
    QSignalBlocker block(mBurstTable);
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
    drawMap();
}

void BurstExtractDialog::drawMap(){
    auto scene=map->scene();scene->clear();
    for(auto& b:mBands)if(b.swath==mSwathCombo->currentText()&&b.pol==mPolCombo->currentText()){
        for(int row=0;row<b.bursts.size();++row){
            auto i=b.bursts[row];QPolygonF shape;
            for(auto p:burstpack::ring(b,i)){
                auto a=p.toArray();shape<<QPointF(a[0].toDouble()*1000,-a[1].toDouble()*1000);
            }
            if(shape.isEmpty())continue;
            auto item=scene->addPolygon(shape);item->setData(0,row);
            item->setToolTip(QString("%1 %2  B%3  ID %4").arg(b.swath,b.pol).arg(i.index+1).arg(i.absoluteId));
        }
    }
    if(scene->items().isEmpty())scene->addText("无地理网格，请按表格选择");
    scene->setSceneRect(scene->itemsBoundingRect());map->fitInView(scene->sceneRect(),Qt::KeepAspectRatio);
    syncMap();
}
void BurstExtractDialog::syncMap(){
    auto sel=checkedBurstIndices();
    for(auto item:map->scene()->items())if(auto polygon=qgraphicsitem_cast<QGraphicsPolygonItem*>(item)){
        int row=item->data(0).toInt();bool active=mBurstTable->currentRow()==row;
        QPen pen(active?QColor("#bc342b"):QColor("#146a97"));pen.setCosmetic(true);pen.setWidth(active?3:1);
        polygon->setPen(pen);polygon->setBrush(sel.contains(row)?QColor("#ffd467"):QColor("#bfdeed"));
        polygon->setZValue(active?1:0);
    }
    double size=0;
    for(auto& b:mBands)if(b.swath==mSwathCombo->currentText()&&b.pol==mPolCombo->currentText())
        for(int j:sel)if(j<b.bursts.size())size+=13.*b.bursts[j].lines*b.bursts[j].samples;
    estimate->setText(QString("已选 %1 个 Burst   ·   预计栅格容量 %2 MiB").arg(sel.size()).arg(size/1048576.,0,'f',1));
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

    if(loadedType!=mSourceType->currentIndex()||loadedPath!=mSourcePath->text().trimmed()){
        QMessageBox::warning(this,"Burst","数据源已更改，请重新载入");return;}
    for(auto b:mBands)if(b.swath==sw&&b.pol==pol){
        QProgressDialog progress("提取并逐像元校验 I/Q…","取消",0,100,this);
        progress.setAutoClose(false);progress.setAutoReset(false);
        QFutureWatcher<QString> watcher;std::atomic<bool> stop{false};QString error;
        connect(&progress,&QProgressDialog::canceled,&progress,[&]{stop=true;});
        connect(&watcher,&QFutureWatcher<QString>::finished,&progress,&QDialog::accept);
        auto src=loadedPath;auto reference=findChild<QLineEdit*>("crossCheck")->text();
        setRunning(true);
        watcher.setFuture(QtConcurrent::run([&]()->QString{
            try{return burstpack::publish(b,sel,src,outDir,role,[&]{return stop.load();},[&](int v){
                QMetaObject::invokeMethod(&progress,"setValue",Qt::QueuedConnection,Q_ARG(int,v));
            },reference);}catch(const std::exception& e){error=QString::fromUtf8(e.what());return {};}
        }));
        progress.exec();watcher.waitForFinished();setRunning(false);
        auto path=watcher.result();
        if(path.isEmpty()){
            mStatus->setText(stop?"已取消":error);
            if(!stop)QMessageBox::warning(this,"Burst",error);
        }else{
            mStatus->setText("已完成 "+path);
            if(mAutoLoad->isChecked()){emit extracted(path);accept();}
        }
        return;
    }
}
