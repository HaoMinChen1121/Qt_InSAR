#include "domain/ProductDirectory.h"
#include <QCursor>
#include "ui/Alos69.h"
#include "ui/NisarWindow.h"
#include "ui/NisarSwipe.h"
#include "ui/NisarDisplay.h"
#include "ui/Nisar68.h"
#include "ui/Audit75.h"
#include "ui/InSARCompare75.h"
#include "ui/RdRgb.h"
#include "ui/RegistrationMetadata.h"
#include "ui/QsarLibrary.h"
#include "ui/ExitGate.h"
#include <QCloseEvent>
#include <QKeyEvent>
#include <qgsproject.h>
#include <qgsmapcanvas.h>
#include "ui/Deformation/LosDialog.h"
#include "ui/Deformation/LosOpen.h"
#include <QTabWidget>
#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include "ui/RadarPreview.h"
#include <QTreeWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QFileInfo>
#include <QDir>
#include "ui/Terrain/TerrainMetadataPanel.h"
#include "ui/Terrain/TerrainDialog.h"
#include "ui/Terrain/VerticalExportDialog.h"
#include "ui/Terrain/VerticalQuality.h"
#include "ui/Terrain/TerrainDirectory.h"
#include "ui/Terrain/TerrainCatalogDialog.h"
#include <QInputDialog>
#include "auxdata/Settings.h"
#include "services/IRegistrationService.h"
#include <QDialogButtonBox>
#include "mainwindow.h"
#include "IconManager.h"
#include "SARibbonBar.h"
#include "SARibbonButtonGroupWidget.h"
#include "SARibbonCategory.h"
#include "SARibbonMenu.h"
#include "SARibbonPanel.h"
#include "SARibbonQuickAccessBar.h"

#include "ui/MapCanvasWidget.h"
#include "ui/LayerPanel.h"
#include "ui/ProcessingMonitorPanel.h"
#include "ui/OverviewWidget.h"
#include "ui/SarMetadataPanel.h"
#include "ui/Registration/RegistrationDialog.h"
#include "ui/Interferogram/InterferogramDialog.h"
#include "ui/BurstExtract/BurstExtractDialog.h"
#include "ui/Filter/FilterUnwrappingDialog.h"
#include "domain/Stage.h"
#include <QCheckBox>
#include "ui/Geocoding/GeocodingDialog.h"
#include "ui/Deformation/DeformationDialog.h"
#include "ui/SlcMetadataDialog.h"
#include "ui/S1MetadataView.h"
#include "ui/GrdWorkbench.h"
#include <QFutureWatcher>
#include "dataaccess/SarProductFactory.h"

#include "controllers/ApplicationController.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QDebug>
#include <QMessageBox>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QCheckBox>
#include <QFormLayout>
#include <QPushButton>
#include <QGridLayout>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget* parent) : SARibbonMainWindow(parent)
{
    initUI();
}

MainWindow::~MainWindow() = default;

void MainWindow::initUI()
{
    setWindowTitle(QStringLiteral("InSAR数据处理系统  V" INSAR_VERSION "[*]"));
    setWindowModified(true);
    setWindowIcon(QIcon(":/icon/icon/app.png"));

    initMapCanvas();
    initLayerPanel();
    initMonitorPanel();
    initOverviewPanel();
    initSarMetadataPanel();

    SARibbonBar* ribbonBar = this->ribbonBar();
    setContentsMargins(1, 0, 1, 0);
    ribbonBar->setContentsMargins(4, 0, 4, 0);

    SARibbonCategory* catFile = ribbonBar->addCategoryPage(QStringLiteral("文件"));
    catFile->setObjectName("catFile");
    createCategoryFile(catFile);

    SARibbonCategory* catReg = ribbonBar->addCategoryPage(QStringLiteral("影像配准"));
    catReg->setObjectName("catRegistration");
    createCategoryRegistration(catReg);

    SARibbonCategory* catIfg = ribbonBar->addCategoryPage(QStringLiteral("干涉图生成"));
    catIfg->setObjectName("catInterferogram");
    createCategoryInterferogram(catIfg);

    SARibbonCategory* catFilt = ribbonBar->addCategoryPage(QStringLiteral("滤波与解缠"));
    catFilt->setObjectName("catFilterUnwrap");
    createCategoryFilterUnwrap(catFilt);

    initSpatialActions();
    auto terrainPage=ribbonBar->addCategoryPage(QStringLiteral("DEM / DSM"));
    terrainPage->setObjectName("catTerrain");
    auto terrainPanel=terrainPage->addPanel(QStringLiteral("高程产品"));
    auto managementPanel=terrainPage->addPanel(tr("产品管理"));
    auto directoryPanel=terrainPage->addPanel(tr("数据目录"));
    auto projection=terrainPage->addPanel(tr("空间参考"));
    auto geometryPanel=terrainPage->addPanel(tr("SAR 几何"));
    auto openTerrain=createAction(tr("自动识别"),":/icon/icon/folder-stats.svg","actTerrainOpen");
    openTerrain->setToolTip(tr("导入或重新设置单个 DEM / DSM / DTM"));
    terrainPanel->addLargeAction(openTerrain);
    connect(openTerrain,&QAction::triggered,this,[this](){
        auto path=QFileDialog::getOpenFileName(this,tr("打开或重新配置高程产品"),{},
            tr("地形栅格 (*.tif *.tiff *.vrt *.hgt *.hgt.zip NASADEM_HGT_*.zip *.img *.asc);;所有文件 (*)"));
        path=terrain::importHgtIfNeeded(this,path);
        TerrainProfile p;
        if(!terrain::configure(this,path,p,false))return;
        setActiveTerrain(path);
        if(mAppController)mAppController->loadTerrain(path);
    });
    auto scanTerrain=[this](const QString& key){
        auto dir=QFileDialog::getExistingDirectory(this,tr("选择地形产品目录"));
        if(dir.isEmpty() || !mAppController)return;
        terrain::TerrainDirectory dialog(this,dir,key);
        if(dialog.exec()!=QDialog::Accepted)return;
        const auto files=dialog.selected();
        for(const auto& file:files){
            auto path=terrain::importHgtIfNeeded(this,file,key);
            if(!path.isEmpty() && terrain::prepareSelection(this,path,key))mAppController->loadTerrain(path);
        }
    };
    auto professional=terrain::professionalButton(this,IconManager::icon("terrain/building",openTerrain->icon()),
        [this,scanTerrain](terrain::ProductEntry entry){
            if(!entry.format.isEmpty()){scanTerrain(entry.key);return;}
            auto path=QFileDialog::getOpenFileName(this,entry.label,{},tr("高程产品 (*.*)"));
            path=terrain::importHgtIfNeeded(this,path,entry.key);
            if(path.isEmpty()||!mAppController)return;
            terrain::Raster input;
            if(!input.open(path)){
                QMessageBox::warning(this,entry.label,tr("无法读取单波段高程栅格，请检查文件格式及坐标系。"));
                return;
            }
            QString choice;
            if(!terrain::confirmProduct(this,entry,terrain::TerrainReaderFactory::identify(path,input.m),input.m,choice))return;
            TerrainProfile profile;
            if(terrain::configure(this,path,profile,false,false,choice))mAppController->loadTerrain(path);
        });
    terrainPanel->addLargeWidget(professional);
    auto folderAction=createAction(tr("打开地形目录"),":/icon/icon/folder-stats.svg","actTerrainDirectory");
    directoryPanel->addLargeAction(folderAction);
    auto catalogAction=createAction(tr("地形目录索引"),":/icon/icon/folder-table.svg","actTerrainCatalog");
    directoryPanel->addLargeAction(catalogAction);
    connect(catalogAction,&QAction::triggered,this,[this]{
        terrain::TerrainCatalogDialog dialog(this);
        if(dialog.exec()!=QDialog::Accepted||!mAppController)return;
        for(const auto& file:dialog.paths){
            auto path=terrain::importHgtIfNeeded(this,file);
            if(!path.isEmpty()&&terrain::prepareSelection(this,path))mAppController->loadTerrain(path);
        }
    });
    auto geoidAction=createAction(tr("格网资源库"),":/icon/icon/folder-stats.svg","actGeoidLibrary");
    directoryPanel->addLargeAction(geoidAction);
    auto quality=terrainPage->addPanel(tr("垂直转换质检"));
    auto editHeight=createAction(tr("高程设置"),":/icon/icon/folder-table.svg","actEditTerrainHeight");
    auto convertHeight=createAction(tr("高程转换与输出"),":/icon/icon/save.svg","actExportTerrainHeight");
    quality->addSmallAction(editHeight);quality->addSmallAction(convertHeight);
    connect(editHeight,&QAction::triggered,this,[this]{editTerrainHeight(mTerrainPath);});
    connect(convertHeight,&QAction::triggered,this,[this]{exportTerrainHeight(mTerrainPath);});
    mVerticalPoint=createAction(tr("高程查询"),":/icon/icon/folder-table.svg","actVerticalPoint");
    mVerticalPoint->setCheckable(true);
    mVerticalPoint->setToolTip("点击地图查询当前地形，右键或 Esc 取消");
    auto audit=createAction(tr("高程质量检查"),":/icon/icon/folder-stats.svg","actVerticalAudit");
    quality->addLargeAction(mVerticalPoint);quality->addLargeAction(audit);
    connect(mVerticalPoint,&QAction::triggered,this,[this](bool checked){
        if(!checked)return;
        if(mTerrainPath.isEmpty()){
            mVerticalPoint->setChecked(false);QMessageBox::information(this,"高程查询","请先选中地形产品。");return;
        }
        if(auto tabs=qobject_cast<QTabWidget*>(centralWidget()))tabs->setCurrentIndex(0);
        mMapCanvasWidget->mapCanvas()->setFocus();
        mMonitorPanel->appendLog("左键点击地图查询当前地形，右键或 Esc 取消。","#4A90D9");
    });
    connect(audit,&QAction::triggered,this,[this]{mVerticalPoint->setChecked(false);runVerticalQuality(true);});
    connect(geoidAction,&QAction::triggered,this,[this]{terrain::GeoidLibrary library(this);library.exec();});
    connect(folderAction,&QAction::triggered,this,[scanTerrain]{scanTerrain({});});
    mTerrainLabel=new QLabel(tr("未指定地形"),this);
    mTerrainLabel->setTextFormat(Qt::PlainText);
    mTerrainLabel->setFixedWidth(mTerrainLabel->fontMetrics().horizontalAdvance("NASADEM · N19W156")+24);
    geometryPanel->addSmallWidget(mTerrainLabel);
    auto manageTerrain=createAction(tr("地形产品列表"),":/icon/icon/layout.svg","actManageTerrain");
    managementPanel->addSmallAction(manageTerrain);
    connect(manageTerrain,&QAction::triggered,this,[this]{
        auto path=mTerrainPanel->chooseTerrain(this);
        if(path.isEmpty() || !mAppController)return;
        if(!QFileInfo(path).isFile()){QMessageBox::warning(this,tr("地形"),tr("找不到所选栅格"));return;}
        TerrainProfile profile;
        if(!TerrainProfile::load(path,profile) && !terrain::configure(this,path,profile,false))return;
        mAppController->loadTerrain(path);
    });
    auto openManifest=createAction(tr("打开地形产品"),":/icon/icon/folder-stats.svg","actOpenTerrainProduct");
    managementPanel->addSmallAction(openManifest);
    connect(openManifest,&QAction::triggered,this,[this]{
        auto file=QFileDialog::getOpenFileName(this,tr("打开地形清单"),{},tr("地形产品 (terrain.qsar)"));
        if(!file.isEmpty() && mLayerPanel)emit mLayerPanel->layerAddRequested({file});
    });
    auto saveManifest=createAction(tr("另存地形产品"),":/icon/icon/save.svg","actSaveTerrainProduct");
    managementPanel->addSmallAction(saveManifest);
    connect(saveManifest,&QAction::triggered,this,[this]{
        const auto path=mTerrainPath;
        if(path.isEmpty()){QMessageBox::information(this,tr("地形"),tr("请先选中高程图层"));return;}
        if(mTerrainPanel->products.saveAs(this,path,mTerrainPanel->displayFor(path)) && mAppController)mAppController->loadTerrain(path);
    });
    auto useTerrain=createAction(tr("设为处理地形"),":/icon/icon/save.svg","actTerrainUse");
    useTerrain->setToolTip(tr("关联配准与干涉任务；地理编码沿用父产品定位表"));
    geometryPanel->addSmallAction(useTerrain);
    connect(useTerrain,&QAction::triggered,this,[this](){
        const auto path=mTerrainPath;TerrainProfile p;
        if(path.isEmpty()){QMessageBox::information(this,tr("地形"),tr("请先导入地形产品"));return;}
        if(!terrain::configure(this,path,p,true))return;
        mRegParams.demPath=path;mIfgParams.demPath=path;
        mRegParams.terrainProfile=p;mIfgParams.terrainProfile=p;
        if(!mTerrainPanel->refreshProfile(path))
            mMonitorPanel->appendLog(tr("高程配置已保存，当前面板未刷新，请重新选择该产品"),"#BB6600");
        mMonitorPanel->appendLog(tr("已关联高程文件，干涉阶段沿用所选参考相位模式  ")+path,"#4A90D9");
    });

    addSpatialActions(projection);

    SARibbonCategory* catGeo = ribbonBar->addCategoryPage(QStringLiteral("地理编码"));
    catGeo->setObjectName("catGeocoding");
    createCategoryGeocoding(catGeo);

    SARibbonCategory* catDef = ribbonBar->addCategoryPage(QStringLiteral("形变分析"));
    catDef->setObjectName("catDeformation");
    createCategoryDeformation(catDef);

    SARibbonCategory* catWF = ribbonBar->addCategoryPage(QStringLiteral("工作流"));
    catWF->setObjectName("catWorkflow");
    createCategoryWorkflow(catWF);

    SARibbonCategory* catBatch = ribbonBar->addCategoryPage(QStringLiteral("批处理"));
    catBatch->setObjectName("catBatch");
    createCategoryBatch(catBatch);

    auto grdPage=ribbonBar->addCategoryPage(tr("SAR 预处理"));
    auto grdPanel=grdPage->addPanel(tr("Sentinel-1 GRD"));
    auto calibrate=createAction(tr("GRD 辐射定标"),":/icon/icon/folder-table.svg","actGrdCalibration");
    auto viewGrd=createAction(tr("打开后向散射"),":/icon/icon/folder-stats.svg","actGrdView");
    grdPanel->addLargeAction(calibrate);grdPanel->addLargeAction(viewGrd);
    auto rdPanel=grdPage->addPanel(tr("RD 地形校正"));
    auto rdOpen=createAction(tr("打开 RD 成果"),":/icon/icon/folder-table.svg","actRdOpen");
    auto rdLinear=createAction(tr("RD 线性显示"),":/icon/icon/folder-stats.svg","actRdLinear");
    rdLinear->setObjectName("actRdLinear");rdLinear->setCheckable(true);
    rdLinear->setToolTip(tr("勾选后所有 RD 功率图层按线性值显示，取消后恢复 dB 拉伸"));
    auto rdRgb=createAction(tr("RD 双极化 RGB"),":/icon/icon/folder-stats.svg","actRdRgb");
    rdPanel->addLargeAction(rdOpen);rdPanel->addLargeAction(rdLinear);rdPanel->addLargeAction(rdRgb);
    auto compareSar=createAction(tr("SAR 成果对比"),":/icon/icon/folder-stats.svg","actSarCompare");
    compareSar->setObjectName("actSarCompare");rdPanel->addLargeAction(compareSar);
    connect(rdOpen,&QAction::triggered,this,[this]{
        auto path=QFileDialog::getOpenFileName(this,tr("打开地形校正成果"),{},tr("地形校正 (terrain_corrected.qsar RD_*.tif);;QSAR (*.qsar)"));
        if(!path.isEmpty())emit mLayerPanel->layerAddRequested({path});
    });
    connect(rdRgb,&QAction::triggered,this,[this]{
        auto path=rdDisplay::compose(this);if(!path.isEmpty())emit mLayerPanel->layerAddRequested({path});
    });
    connect(calibrate,&QAction::triggered,this,[this]{grd::run(this,[this](QString path){emit mLayerPanel->layerAddRequested({path});});});
    connect(viewGrd,&QAction::triggered,this,[this]{
        auto f=QFileDialog::getOpenFileName(this,tr("打开 GRD 后向散射成果"),{},tr("后向散射 (calibrated.qsar filtered.qsar);;QSAR (*.qsar)"));
        if(!f.isEmpty())emit mLayerPanel->layerAddRequested({f});
    });
    SARibbonCategory* catTools = ribbonBar->addCategoryPage(QStringLiteral("工具"));
    catTools->setObjectName("catTools");
    createCategoryTools(catTools);

    createQuickAccessBar();
    createRightButtonGroup();

    setMinimumWidth(900);
    setRibbonTheme(SARibbonTheme::RibbonThemeOffice2021Blue);
    ribbonBar->setRibbonStyle(SARibbonBar::RibbonStyleLooseThreeRow);
    showMaximized();
}

void MainWindow::initMapCanvas()
{
    mMapCanvasWidget = new MapCanvasWidget(this);
    mMapCanvasWidget->mapCanvas()->viewport()->installEventFilter(this);
    mMapCanvasWidget->mapCanvas()->installEventFilter(this);
    auto tabs648=new QTabWidget(this);
    tabs648->addTab(mMapCanvasWidget,tr("地图"));
    setCentralWidget(tabs648);

    connect(mMapCanvasWidget, &MapCanvasWidget::canvasExtentChanged,
            this, [this](const QgsRectangle& /*extent*/) {
    });
    connect(mMapCanvasWidget, &MapCanvasWidget::mapClicked,
            this, [this](const QgsPointXY& /*point*/) {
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
    auto stack=new QStackedWidget(mOverviewDock);
    stack->setObjectName("overviewStack");stack->addWidget(mOverviewWidget);
    mOverviewDock->setWidget(stack);

    addDockWidget(Qt::LeftDockWidgetArea, mOverviewDock);

    connect(mMapCanvasWidget, &MapCanvasWidget::canvasExtentChanged,
            mOverviewWidget, &OverviewWidget::onMainExtentChanged);

    connect(mOverviewWidget, &OverviewWidget::extentChangeRequested,
            mMapCanvasWidget, [this](const QgsRectangle& extent) {
        mMapCanvasWidget->setCanvasExtent(extent);
    });
}

void MainWindow::initSarMetadataPanel()
{
    mSarMetadataDock = new QDockWidget(QStringLiteral("SAR 元数据"), this);
    mSarMetadataDock->setObjectName("SarMetadataDock");
    mSarMetadataDock->setAllowedAreas(Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    mSarMetadataDock->setMinimumWidth(280);
    mSarMetadataDock->setMaximumWidth(600);

    mSarMetadataPanel = new SarMetadataPanel(mSarMetadataDock);
    mSarMetadataDock->setWidget(mSarMetadataPanel);

    addDockWidget(Qt::RightDockWidgetArea, mSarMetadataDock);
    mTerrainDock=new QDockWidget(QStringLiteral("DEM / DSM 元数据"),this);
    mTerrainDock->setObjectName("TerrainMetadataDock");
    mTerrainDock->setMinimumWidth(280);mTerrainDock->setMaximumWidth(600);
    mTerrainDock->setAllowedAreas(Qt::RightDockWidgetArea|Qt::BottomDockWidgetArea);
    mTerrainPanel=new TerrainMetadataPanel(mTerrainDock);
    mTerrainDock->setWidget(mTerrainPanel);
    addDockWidget(Qt::RightDockWidgetArea,mTerrainDock);
    tabifyDockWidget(mSarMetadataDock,mTerrainDock);
    mPhaseDock=new QDockWidget(QStringLiteral("处理产品元数据"),this);
    mPhaseDock->setObjectName("PhaseMetadataDock");
    mPhaseInfo=new QTreeWidget(mPhaseDock);
    mPhaseInfo->setHeaderLabels({"属性","值"});
    mPhaseInfo->setRootIsDecorated(true);
    mPhaseInfo->setIndentation(13);
    mPhaseInfo->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(mPhaseInfo,&QTreeWidget::customContextMenuRequested,this,[this](QPoint p){
        auto item=mPhaseInfo->itemAt(p);if(!item)return;
        QMenu menu;auto copy=menu.addAction(tr("复制属性值"));auto all=menu.addAction(tr("复制全部属性"));
        auto choice=menu.exec(mPhaseInfo->viewport()->mapToGlobal(p));
        if(choice==copy)QApplication::clipboard()->setText(item->text(1));
        if(choice==all){
            QStringList lines;
            for(QTreeWidgetItemIterator it(mPhaseInfo);*it;++it)lines<<(*it)->text(0)+"\t"+(*it)->text(1);
            QApplication::clipboard()->setText(lines.join("\n"));
        }
    });
    mPhaseDock->setMinimumWidth(375);
    mPhaseInfo->setColumnWidth(0,172);mPhaseInfo->setWordWrap(true);mPhaseInfo->setTextElideMode(Qt::ElideMiddle);
    mPhaseInfo->setAlternatingRowColors(true);
    mPhaseDock->setWidget(mPhaseInfo);
    addDockWidget(Qt::RightDockWidgetArea,mPhaseDock);
    tabifyDockWidget(mSarMetadataDock,mPhaseDock);
    resizeDocks({mSarMetadataDock}, {320}, Qt::Horizontal);
    mSarMetadataDock->raise();
}

void MainWindow::setActiveTerrain(const QString& path,const QString& caption){
    mTerrainPath=path;
    const auto title=caption.isEmpty()?QFileInfo(path).completeBaseName():caption;
    mTerrainLabel->setText(path.isEmpty()?tr("未指定地形"):
        mTerrainLabel->fontMetrics().elidedText(title,Qt::ElideMiddle,mTerrainLabel->width()-4));
    mTerrainLabel->setToolTip(path.isEmpty()?QString():title+"\n"+path);
}

#include <qgsrubberband.h>
#include <qgscoordinatetransform.h>
#include <qgsproject.h>
#include <QMouseEvent>
#include <qgsmapcanvas.h>
#include <qgsgeometry.h>
class LosLegend final: public QWidget {
public:
    QString band;double limit=0;
    LosLegend(){setMinimumWidth(300);}
    QSize sizeHint()const override{return QSize(310,72);}
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);
        QRect r=rect().adjusted(6,0,-6,0);
        int mid=r.center().y();
 if(band=="differencelevel"){
 p.drawText(r.left(),mid-14,"绝对差等级（mm）");
 QStringList colors={"#13764e","#70ba65","#efd349","#ef882c","#d43136","#9033b5","#45086d"},labels={"≤0.5","≤1","≤2","≤5","≤10","≤20",">20"};
 for(int i=0;i<7;i++){int w=r.width()/7,x=r.left()+i*w;p.fillRect(x,mid-7,w,13,QColor(colors[i]));p.drawText(QRect(x,mid+6,w,23),Qt::AlignCenter,labels[i]);}return;}
 if(band=="patchid"||band=="candidatecycle"){p.drawText(r,Qt::AlignCenter,band=="patchid"?"同号八邻域 · 斑块 ID":"疑似整周 · 有符号周数");return;}
 bool diff=band=="difference_mm";
        QLinearGradient g(r.left(),0,r.right(),0);
        g.setColorAt(0,QColor("#2166ac"));g.setColorAt(.5,Qt::white);g.setColorAt(1,QColor("#b2182b"));
        p.fillRect(r.left(),mid-6,r.width(),12,g);
        auto row=r;row.setBottom(mid-7);
        p.drawText(row,Qt::AlignLeft|Qt::AlignVCenter,diff?"本地偏低":"远离卫星");
        p.drawText(row,Qt::AlignCenter,diff?"本地 − ASF (mm)":"LOS (mm)");
        p.drawText(row,Qt::AlignRight|Qt::AlignVCenter,diff?"本地偏高":"接近卫星");
        row=r;row.setTop(mid+7);
        QString t=limit>0?QString::number(limit,'g',5):QString();
        p.drawText(row,Qt::AlignLeft|Qt::AlignVCenter,"−"+t);
        p.drawText(row,Qt::AlignCenter,"0");
        p.drawText(row,Qt::AlignRight|Qt::AlignVCenter,"+"+t);
    }
};
void MainWindow::resetLosView(){
    asfBand.clear();
    qDeleteAll(burstFrames);burstFrames.clear();burstFiles.clear();
    if(losFrame)losFrame->hide();
    if(losLegend){losLegend->band.clear();losLegend->limit=0;losLegend->update();}
}
void MainWindow::clearPhaseMetadata(){resetLosView();mPhaseInfo->clear();showOutputGrid({},{});}

void MainWindow::editTerrainHeight(QString path){
    if(path.isEmpty()){QMessageBox::information(this,"高程设置","请先选择地形产品。");return;}
    TerrainProfile p;
    if(!terrain::configure(this,path,p,false))return;
    auto sync=[&](auto& task){
        if(!task.demPath.isEmpty()&&QFileInfo(task.demPath)==QFileInfo(path)){
            task.terrainProfile=p;
            if(!p.ready()){
                task.demPath.clear();
                mMonitorPanel->appendLog("高程配置仅供显示，已解除任务的处理地形关联。","#BB6600");
            }
        }
    };
    sync(mRegParams);sync(mIfgParams);
    if(mAppController)mAppController->loadTerrain(path);
    mTerrainPanel->refreshProfile(path);
}
void MainWindow::exportTerrainHeight(QString path){
    mVerticalPoint->setChecked(false);
    auto output=terrain::showVerticalExport(this,path);
    if(!output.isEmpty()&&mAppController)mAppController->loadTerrain(output);
}

void MainWindow::runVerticalQuality(bool batch,double lon,double lat){
    const auto file=mTerrainPath;TerrainProfile p;
    if(file.isEmpty()){QMessageBox::information(this,"垂直转换质检","请先选中地形产品。");return;}
    if(!TerrainProfile::load(file,p)||!p.ready()){
        QMessageBox::information(this,"垂直转换质检","请先核实高程基准、单位及格网并保存高程设置。");return;
    }
    terrain::showVerticalQuality(this,file,p,batch,lon,lat);
}

bool MainWindow::eventFilter(QObject* obj,QEvent* event){
    if(mVerticalPoint&&mVerticalPoint->isChecked()&&mMapCanvasWidget){
        auto canvas=mMapCanvasWidget->mapCanvas();
        if(event->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape){
            mVerticalPoint->setChecked(false);return true;
        }
        if(obj==canvas->viewport()&&event->type()==QEvent::MouseButtonPress){
            auto mouse=static_cast<QMouseEvent*>(event);
            mVerticalPoint->setChecked(false);
            if(mouse->button()!=Qt::LeftButton)return true;
            try{
                auto xy=canvas->getCoordinateTransform()->toMapCoordinates(mouse->pos());
                auto from=canvas->mapSettings().destinationCrs();
                auto to=QgsCoordinateReferenceSystem::fromEpsgId(4326);
                QgsCoordinateTransform conversion(from,to,QgsProject::instance());
                if(!from.isValid()||!to.isValid()||!conversion.isValid()){
                    QMessageBox::warning(this,"高程查询","请先设置有效的画布坐标系。");return true;
                }
                auto ll=conversion.transform(xy);
                if(!std::isfinite(ll.x())||!std::isfinite(ll.y())||std::abs(ll.x())>180||std::abs(ll.y())>90)
                    QMessageBox::warning(this,"高程查询","画布坐标超出经纬度范围。");
                else runVerticalQuality(false,ll.x(),ll.y());
            }catch(const QgsCsException&){QMessageBox::warning(this,"高程查询","无法转换画布坐标，请检查画布 CRS。");}
            return true;
        }
    }
    if(!burstFrames.isEmpty()&&event->type()==QEvent::MouseButtonPress){
        auto e=static_cast<QMouseEvent*>(event);
        auto canvas=mMapCanvasWidget->mapCanvas();
        if(obj==canvas->viewport()&&e->button()==Qt::LeftButton&&e->modifiers().testFlag(Qt::AltModifier)){
            auto pt=canvas->getCoordinateTransform()->toMapCoordinates(e->pos());
            for(int j=0;j<burstFrames.size();++j){
                if(burstFrames[j]->asGeometry().contains(&pt)){
                    mLayerPanel->focusBurst(burstFiles[j]);return true;
                }
            }
        }
    }
    return SARibbonMainWindow::eventFilter(obj,event);
}
bool MainWindow::showPhaseMetadata(const QString& path,const QString& manifest){
    bool hadFrames=!burstFrames.isEmpty();
    resetLosView();
    if(alosui::metadata(mPhaseInfo,path)){
        showOutputGrid({},{});mPhaseDock->show();mPhaseDock->raise();return true;
    }
    double nisarLimit=0;
    if(nisarView::show(mPhaseInfo,path,nisarLimit)){
        if(losLegend){losLegend->limit=nisarLimit;losLegend->update();}
        showOutputGrid({},{});mPhaseDock->show();mPhaseDock->raise();return true;
    }
    if(rdDisplay::show(mPhaseInfo,path,manifest)||registrationMetadata::show(mPhaseInfo,path,manifest)){
        showOutputGrid({},{});mPhaseDock->show();mPhaseDock->raise();return true;
    }
    const QFileInfo file(path);
    if(file.dir().exists("asfdiagnostic.qsar")){
 asfBand=path;auto dir=file.dir();auto key=file.completeBaseName().toLower();
 auto q=QDir(asfPath)==dir&&!asfStats.isEmpty()?asfStats:stage::read(dir.filePath("asfdiagnostic_quality.json"));
 losLegend->band=key;losLegend->limit=key=="difference_mm"?q["thresholdMm"].toDouble(2):35;losLegend->update();
 mPhaseInfo->clear();
 auto group=[&](QString title){auto n=new QTreeWidgetItem(mPhaseInfo,QStringList{title});n->setFirstColumnSpanned(true);n->setExpanded(true);return n;};
 auto root=group("ASF 差异诊断 · 本地减 ASF");
 auto add=[&](QString k,QString v){auto item=new QTreeWidgetItem(root,QStringList{k,v});item->setToolTip(1,v);};
 add("当前波段",file.fileName());add("极化",q["polarization"].toString());
 for(auto kv:QStringList{"配对像元|paired","共同参考|commonReferencePixels","Bias mm|biasMm","MAE mm|maeMm","RMSE mm|rmseMm","绝对差 P95 mm|p95AbsMm","峰值 mm|maxAbsMm","阈值 mm|thresholdMm","超限像元|anomalies","超限面积 km²|areaKm2","斑块|patches","候选|candidates","整周 mm|periodMm"} ){
 auto k=kv.section('|',1,1);auto raw=q[k].toDouble();
 bool integer=QStringList{"paired","commonReferencePixels","anomalies","patches","candidates"}.contains(k);
 add(kv.section('|',0,0),QString::number(raw,'f',integer?0:k=="periodMm"?5:4));
 root->child(root->childCount()-1)->setToolTip(1,QString::number(raw,'g',17));
 }
 auto bins=q["levels"].toArray();
 if(bins.size()==7){root=group("绝对差 mm · 像元 / km² / 占比");int j=0;for(QString k:QStringList{"[0, 0.5]","(0.5, 1]","(1, 2]","(2, 5]","(5, 10]","(10, 20]","> 20"}){
 int n=bins.at(j++).toInt();add(k,QString("%1 / %2 / %3%").arg(n).arg(n*q["pixelAreaKm2"].toDouble(),0,'f',4).arg(100.*n/qMax(1,q["paired"].toInt()),0,'f',6));}}
 root=group("分组 · 样本数 / RMSE mm");auto g=q["groups"].toObject();for(auto k:g.keys()){auto v=g[k].toObject();add(k.startsWith("grade_")?"可靠等级 "+k.section('_',-1):k,QString("%1 / %2").arg(v["pixels"].toInt()).arg(v["rmseMm"].toDouble(),0,'f',4));
 if(v.contains("ratePct"))add("等级 "+k.section('_',-1)+" 超限",QString("%1 / %2%").arg(v["excess"].toInt()).arg(v["ratePct"].toDouble(),0,'f',4));}
 mPhaseDock->show();mPhaseDock->raise();return true;}
 if(file.dir().exists("burst.qsar")){
        auto dir=file.dir();
        auto stem=file.completeBaseName().section('_',0,-2);
        auto report=stage::read(dir.filePath("burst_quality.json"));
        auto rows=report["bursts"].toArray();
        bool joint=file.suffix()=="vrt";
        mPhaseInfo->clear();
        auto section=[&](QString label){
            auto node=new QTreeWidgetItem(mPhaseInfo,QStringList{label});
            node->setFirstColumnSpanned(true);node->setExpanded(true);
            node->setBackground(0,QColor("#dbeaf4"));return node;
        };
        auto g=section("Burst · 雷达坐标");
        auto add=[&](QString k,QJsonValue v){
            if(v.isUndefined()||v.isNull())return;
            auto value=v.toVariant().toString();
            auto row=new QTreeWidgetItem(g,QStringList{k,value});row->setToolTip(0,k);row->setToolTip(1,value);
        };
        add("来源",report["sourceKind"]);add("子条带",report["swath"]);add("极化",report["polarization"]);
        add("当前文件",file.fileName());add("产品 Burst 数",rows.size());
        add("地图定位","Alt + 左键选择覆盖区");
        if(joint)add("组织方式",stem=="subset"?"连续子集 · 保留重叠":"联合预览 · 不保证连续");
        auto pairs=report["stack"].toObject()["overlaps"].toArray();
        if(pairs.isEmpty()&&rows.size()>1)pairs=burstOverlap::pairs(dir,rows);
        for(auto pair:pairs){
            auto a=pair.toObject();
            g=section(QString("重叠诊断 · B%1 / B%2").arg(a["previous"].toInt()).arg(a["current"].toInt()));
            add("时间重叠 (行)",a["theoreticalRows"]);
            if(a["available"].toBool()){
                add("有效交集 (行)",a["validRows"]);add("匹配像元对",a["validPixels"]);
                add("有效占比 (%)",QString::number(a["validPercent"].toDouble(),'f',3));
            }else add("交集","无可比较行或缺少注释");
        }
        for(auto item:rows){
            auto o=item.toObject();auto base=o["name"].toString();
            if(!joint&&stem!=base)continue;
            if(base!=QFileInfo(base).fileName())continue;
            auto meta=stage::read(dir.filePath(base+".json"));
            auto t=meta["burst"].toObject(),sensor=meta["sensor"].toObject();
            g=section(base);g->setExpanded(!joint||item==rows.first());
            add("卫星",sensor["missionId"]);add("轨道方向",sensor["orbitDirection"]);
            add("波长 (m)",sensor["wavelength"]);add("距离采样 (m)",sensor["rangeSpacing"]);
            add("方位采样 (m)",sensor["azimuthSpacing"]);add("绝对编号",t["absoluteId"]);
            add("开始 UTC",t["azimuthTime"]);add("附加微秒",o["azimuthSubMsUs"]);
            add("方位间隔 (s)",o["azimuthTimeInterval"]);add("源起始行 (0 基)",o["firstLine0"]);
            add("联合起始行 (0 基)",o["stackFirstLine0"]);add("列数",o["samples"]);add("行数",o["lines"]);
            add("前段重叠估计 (行)",o["overlapPreviousRowsEstimate"]);add("有效像元",o["validPixels"]);
            add("掩膜来源",o["maskSource"]);add("复数回读像元",o["verifiedComplexPixels"]);
            add("跨来源一致像元",o["crossCheckedPixels"]);
        }
        auto canvas=mMapCanvasWidget->mapCanvas();
        canvas->viewport()->installEventFilter(this);
        auto features=stage::read(dir.filePath("burst_footprints.geojson"))["features"].toArray();
        QgsRectangle extent;bool first=true;
        auto crs=QgsCoordinateReferenceSystem::fromEpsgId(4326);
        auto dest=canvas->mapSettings().destinationCrs();
        if(!dest.isValid()&&mAppController){
            mAppController->followProject();
            dest=canvas->mapSettings().destinationCrs();
        }
        if(!dest.isValid())return false;
        for(auto feature:features){
            auto f=feature.toObject();auto base=f["properties"].toObject()["name"].toString();
            auto coords=f["geometry"].toObject()["coordinates"].toArray();
            if(coords.isEmpty()||base!=QFileInfo(base).fileName())continue;
            QgsPolylineXY ring;
            for(auto pair:coords.first().toArray()){
                auto a=pair.toArray();if(a.size()==2&&a[0].isDouble()&&a[1].isDouble())ring<<QgsPointXY(a[0].toDouble(),a[1].toDouble());
            }
            if(ring.size()<4)continue;
            auto geom=QgsGeometry::fromPolygonXY({ring});
            try{geom.transform(QgsCoordinateTransform(crs,dest,QgsProject::instance()));}catch(const QgsCsException&){continue;}
            auto frame=new QgsRubberBand(canvas,Qgis::GeometryType::Polygon);
            frame->setStrokeColor(base==stem?QColor("#e17300"):QColor("#1477aa"));
            frame->setFillColor(base==stem?QColor(255,164,33,80):QColor(36,151,203,35));
            frame->setWidth(2);frame->setToGeometry(geom,dest);frame->show();
            burstFrames<<frame;burstFiles<<dir.filePath(base+"_amplitude.tif");
            if(first){extent=geom.boundingBox();first=false;}else extent.combineExtentWith(geom.boundingBox());
        }
        if(!first&&(!hadFrames||!canvas->extent().intersects(extent))){extent.scale(1.15);canvas->setExtent(extent);canvas->refresh();}
        mPhaseDock->show();mPhaseDock->raise();return true;
    }
    if(!file.fileName().startsWith("S1_")&&file.fileName()!="external_los_disp_mm.tif")return false;
    auto folder=file.dir();
    const bool displacement=folder.exists("displacement_quality.json");
    const bool filtered=folder.exists("filtered_quality.json"),geo=folder.exists("geocoded_quality.json");
    const bool unwrap=folder.exists("unwrap_quality.json");
    if(!displacement&&!filtered&&!geo&&!unwrap && !folder.exists("ifg_geometry.json"))folder.cdUp();
    QFile report(folder.filePath(displacement?"displacement_quality.json":filtered?"filtered_quality.json":geo?"geocoded_quality.json":unwrap?"unwrap_quality.json":"ifg_geometry.json"));
    if(!report.open(QIODevice::ReadOnly))return false;
    auto doc=QJsonDocument::fromJson(report.readAll()).object();
    const auto pol=doc["externalLos"].toBool()?QStringLiteral("未声明"):file.fileName().section('_',1,1);
    if(!displacement&&!unwrap&&!geo&&!filtered){
        QJsonObject selected;
        for(auto item:doc["products"].toArray())
            if(item.toObject()["polarization"].toString()==pol)selected=item.toObject();
        for(QString key:QStringList{"processingHistory","created","source","version"})
            if(doc.contains(key))selected[key]=doc.value(key);
        doc=selected;
    }
    if(doc.isEmpty())return false;
    mPhaseInfo->clear();
    QTreeWidgetItem* group=nullptr;
    auto section=[&](QString title,bool expanded=true){
        group=new QTreeWidgetItem(mPhaseInfo,QStringList{title});
        group->setFirstColumnSpanned(true);group->setExpanded(expanded);
        group->setBackground(0,QColor("#dbeaf4"));
    };
    section(tr("产品信息"));
    auto add=[&](QString k,QJsonValue v){
        if(v.isUndefined()||v.isNull())return;
        auto value=v.isDouble()?QString::number(v.toDouble(),'g',8):v.toString();
        if(value.isEmpty())value=QStringLiteral("未记录");
        auto row=new QTreeWidgetItem(group,{k,value});
        row->setToolTip(0,k);row->setToolTip(1,value);
    };
    add("产品",displacement?"LOS 相对位移":filtered?"雷达滤波":geo?"地理编码":unwrap?"解缠相位":"干涉图");add("极化",pol);add("产品生成版本",doc["version"]);add("软件版本",INSAR_VERSION);
    add("文件",file.fileName());
    const auto gridInfo=doc["outputGrid"].toObject();
    if(!gridInfo.isEmpty()){
        section(tr("地图目标格网"));
        add("格网来源",gridInfo["policy"]);add("参考文件",gridInfo["reference"]);
        add("跨 UTM 分带",gridInfo["crossesZones"].toBool()?tr("是"):tr("否"));
        add("列数",gridInfo["width"]);add("行数",gridInfo["height"]);
        add("像元约定",gridInfo["pixelRegistration"]);
        add("中央经线 (°)",gridInfo["centralMeridianDeg"]);
        add("最大抽样尺度偏差",gridInfo["maxSampledScaleError"]);
        add("已复核地图文件",doc["verifiedGridCount"]);
        add("水平坐标系",gridInfo["wkt"]);
        const auto heightInfo=doc["demPreflight"].toObject();
        add("DEM 抽检",heightInfo["status"]);add("抽检有效数",heightInfo["usable"]);
        add("抽检总数",heightInfo["samples"]);add("高程换算",heightInfo["conversion"]);
    }
    auto keyLegend=radarPreview::legend(file.fileName());
    if(!keyLegend.isEmpty()){
        section(tr("类别图例"));
        for(auto t:keyLegend.split("  ",Qt::SkipEmptyParts)){
            add(t.left(1),t.mid(1));
            if(!file.fileName().contains("_conncomp")&&!file.fileName().contains("_components")){
                auto row=group->child(group->childCount()-1);
                row->setBackground(0,radarPreview::color(t.left(1).toInt()));row->setForeground(0,Qt::white);
            }
        }
    }
    section(tr("来源和处理历史"),false);
    add("来源",doc["source"]);add("生成时间 UTC",doc["created"]);
    for(auto step:doc["processingHistory"].toArray()){
        auto s=step.toObject();
        add("处理历史",s["stage"].toString()+" · "+s["version"].toString()+" · "+s["directory"].toString()+" · "+s["created"].toString());
    }
    if(doc["processingHistory"].toArray().size()<2){
        for(const auto& p:provenance::trace(folder,doc))add("来源回溯",p);
    }
    section(tr("处理参数与质量"));
    auto scope=doc["commonScope"].toObject();
    add("统一阈值",scope["threshold"]);add("统一合格像元",scope["pixels"]);add("统一残差点",scope["residues"]);
    if(displacement){
        section(doc["externalLos"].toBool()?tr("外部 LOS 位移 · 毫米 · 正值朝向卫星"):tr("视线向位移 · 早至晚"));
        if(doc["externalLos"].toBool()){
            add("原始单位",doc["inputUnit"]);add("原始正方向",doc["inputPositive"]);
            add("质量依据",QStringLiteral("仅有效像元，无质量等级及参考点"));
        }
        auto obs=doc["observation"].toObject();
        add("主影像",obs["masterTime"]);add("辅影像",obs["slaveTime"]);
        add("波长 (m)",obs["wavelengthM"]);add("mm/rad",doc["mmPerRad"]);
        add("参考方法",doc["referenceMethod"]);
        const auto cycles76=doc["cycleCandidates"].toObject();
        if(!cycles76.isEmpty()){
            add("整周长度 (mm)",cycles76["periodMm"]);add("相邻跳变候选",cycles76["edgePixels"]);
            if(cycles76["asfAvailable"].toBool())add("ASF 近整周候选",cycles76["asfPixels"]);
        }
        const auto height76=doc["heightDiagnostic"].toObject();
        if(!height76.isEmpty()){
            add("高程诊断",height76["status"]);add("去平面偏相关",height76["partialCorrelation"]);
            add("高程项 (mm/km)",height76["mmPerKmHeight"]);
        }
        add("参考相位 (rad)",doc["referenceRad"]);add("参考像元",doc["referencePixels"]);
        add("最低等级",doc["minimumGrade"]);add("连通域",doc["component"]);add("有效像元",doc["validPixels"]);
        add("覆盖率 (%)",doc["gridCoveragePercent"]);
        double L=doc["limitMm"].toDouble();
        losLegend->limit=L;losLegend->update();
        auto roi=doc["referenceXYWH0"].toArray();
        if(roi.size()==4){
            auto ds=los::DS(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)),GDALClose);
            double gt[6];
            if(ds&&ds->GetGeoTransform(gt)==CE_None&&ds->GetSpatialRef()){
                auto crs=QgsCoordinateReferenceSystem::fromWkt(QString::fromUtf8(ds->GetProjectionRef()));
                auto pt=[&](double x,double y){return QgsPointXY(gt[0]+gt[1]*x+gt[2]*y,gt[3]+gt[4]*x+gt[5]*y);};
                double x=roi[0].toDouble(),y=roi[1].toDouble(),u=x+roi[2].toDouble(),v=y+roi[3].toDouble();
                if(!losFrame)losFrame=new QgsRubberBand(mMapCanvasWidget->mapCanvas(),Qgis::GeometryType::Line);
                losFrame->setColor(QColor("#ffad00"));losFrame->setWidth(2);
                QgsMultiPolylineXY lines76;
                for(auto region:doc["referenceRegionsXYWH0"].toArray()){
                    auto a=region.toArray();if(a.size()!=4)continue;
                    double l=a[0].toDouble(),t=a[1].toDouble(),r=l+a[2].toDouble(),b=t+a[3].toDouble();
                    lines76.append(QgsPolylineXY{pt(l,t),pt(r,t),pt(r,b),pt(l,b),pt(l,t)});
                }
                if(lines76.isEmpty())lines76.append(QgsPolylineXY{pt(x,y),pt(u,y),pt(u,v),pt(x,v),pt(x,y)});
                losFrame->setToGeometry(QgsGeometry::fromMultiPolylineXY(lines76),crs);
                losFrame->show();
            }
        }
        add("参考区有效率 (%)",doc["referenceValidPercent"]);
        add("参考标准差 (mm)",doc["referenceStdMm"]);add("参考 MAD (mm)",doc["referenceMadMm"]);
        auto trend=[&](QString title,QJsonObject f){
            if(f.isEmpty())return;
            section(title);add("东向 (mm/km)",f["eastMmKm"]);add("北向 (mm/km)",f["northMmKm"]);
            add("平面 R²",f["rSquared"]);add("残差 RMS (mm)",f["residualRmsMm"]);
        };
        add("蓝 · 远离 (mm)",-L);add("白 · 参考 (mm)",0.0);add("红 · 接近 (mm)",L);
        trend("全图平面趋势",doc["plane"].toObject());
        auto cmp=doc["localMinusASF"].toObject();
        if(!cmp.isEmpty()){
            trend("共同区 · 本地",cmp["localPlane"].toObject());
            trend("共同区 · ASF",cmp["asfPlane"].toObject());
            trend("共同区 · 差值",cmp["differencePlane"].toObject());
            section(tr("本地 − ASF"));
            add("共同像元",cmp["pixels"]);add("ASF mm/rad",cmp["asfSlopeMmPerRad"]);
            add("偏差 (mm)",cmp["meanMm"]);add("RMSE (mm)",cmp["rmsMm"]);add("P95 绝对差 (mm)",cmp["p95AbsMm"]);
        }
    }else if(filtered||geo){
        auto qa=doc["filterQuality"].toObject();
        add("共同有效像元",qa["commonPixels"]);add("滤波前残差点",qa["residuesBefore"]);
        add("滤波后残差点",qa["residuesAfter"]);add("残差减少 (%)",qa["residueReductionPercent"]);
        add("相位变化 RMS (rad)",qa["wrappedChangeRmseRad"]);
        auto cmp=doc["comparison"].toObject();
        add("插值比例 (%)",cmp["interpolatedPercent"]);add("回退像元",cmp["fallbackPixels"]);
        add("相对最近邻 RMSE (rad)",cmp["rmseRad"]);add("差值超过 π",cmp["overPi"]);
        add("P99 |差值| (rad)",cmp["p99Rad"]);add("异常簇数",cmp["clusterCount"]);add("最大簇像元",cmp["largestCluster"]);
        section(tr("网格与算法"));
        auto label=[](QJsonValue v)->QJsonValue{
            if(v=="nearest")return QStringLiteral("最近邻");
            if(v=="component bilinear + nearest fallback")return QStringLiteral("连通域双线性，失败回退最近邻");
            if(v=="RangeDoppler")return QStringLiteral("距离多普勒");
            if(v=="parentRadarLookup")return QStringLiteral("父产品雷达定位表");
            return v;
        };
        add("宽度",doc["width"]);add("高度",doc["height"]);add("滤波",doc["filter"]);
        add("α",doc["filterAlpha"]);add("FFT",doc["filterWindow"]);add("相位重采样",label(doc["method"]));add("几何模型",label(doc["geocodingModel"]));
        add("质量波段重采样",label(doc["qualityMethod"]));add("定位方式",label(doc["geolocationMode"]));
        add("目标 EPSG",doc["targetEPSG"]);
        add("有效像元",doc["validPixels"]);add("插值像元",doc["interpolatedPixels"]);
        add("坐标系",doc["crs"]);add("定位索引",doc["radarLookup"]);
    }else if(unwrap){
        add("水体",doc["waterPixels"]);add("未知",doc["unknownPixels"]);add("掩膜",doc["validityMode"]);
        add("水域估计视数（诊断）",doc["looksEstimate"]);add("耗时 (ms)",doc["elapsedMs"]);
        add("正残差点",doc["positiveResidues"]);add("负残差点",doc["negativeResidues"]);
        add("改进次数",doc["network"].toObject()["completedImprovements"]);
        if(doc.contains("algorithm")){
            add("算法",doc["algorithm"]);add("初始化",doc["init"]);add("代价模型",doc["costModel"]);
            add("假设独立视数",doc["looksAssumed"]);add("滤波",doc["filter"]);
            if(doc.contains("snaphuCoverage"))add("可靠覆盖率 (%)",100*doc["snaphuCoverage"].toDouble());add("排除像元",doc["excludedPixels"]);
            if(doc.contains("tileCount")){
                add("解缠分块数",doc["tileCount"]);add("单侧重叠（像元）",doc["halo"]);
                add("弱匹配",doc["weakPairs"]);add("整周冲突",doc["cycleConflicts"]);
                add("跨缝大于 π 候选",doc["seamDiagnostics"].toObject()["overPiCandidates"]);
                add("跳过区像元",doc["unprocessedPixels"]);
            }
            add("终止代价",doc["network"].toObject()["finalCost"]);
        }
        add("坐标",doc["mapGrid"].toBool()?"地图":"雷达");
        add("相干性阈值",doc["coherenceMin"]);add("集中度阈值",doc["concentrationMin"]);
        add("合格像元",doc["eligible"]);add("保留像元",doc["kept"]);
        add("独立域总像元",doc["localKept"]);add("全部连通域",doc["regions"]);
        if(doc.contains("independentRegions"))add("保留域数",doc["independentRegions"].toArray().size());
        add("重缠 RMSE (rad)",doc["rewrapRmseRad"]);
        add("主域候选边",doc["cycleCandidateEdges"]);
        if(doc.contains("cycleClusters"))add("全部候选簇",doc["cycleClusters"].toArray().size());
        if(doc.contains("localOutput"))add("局部相位说明","每域独立零点，禁止直接跨域比较");
    }else{
        add("滤波",doc["filter"]);add("α",doc["filterAlpha"]);add("FFT",doc["filterWindow"]);
        if(doc["epsg"].toInt()>0)add("EPSG",doc["epsg"]);
        add("距离向多视",doc["rangeLooks"]);add("方位向多视",doc["azimuthLooks"]);
        add("垂直基线 (m)",doc["perpendicularM"]);add("相位参考",doc["phaseReference"]);
        add("地图相干性均值",doc["meanMapCoherence"]);add("相位集中度均值",doc["meanMapCorr"]);
        auto audit=doc["referenceChecks"].toObject();
        add("加密单元",audit["refinedCells"]);
        add("加密前 RMS (rad)",audit["adaptiveBefore"].toObject()["rmseRad"]);
        add("加密后 RMS (rad)",audit["adaptiveAfter"].toObject()["rmseRad"]);
        add("加密后最大值 (rad)",audit["adaptiveAfter"].toObject()["maxAbsRad"]);
    }
    section(tr("文件路径"),false);add("数据",file.absoluteFilePath());add("质量报告",report.fileName());
    mPhaseDock->show();mPhaseDock->raise();return true;
}

void MainWindow::showTerrainTab(bool terrain){
    auto dock=terrain?mTerrainDock:mSarMetadataDock;
    dock->show();dock->raise();
}

QAction* MainWindow::createAction(const QString& text, const QString& iconurl, const QString& objName)
{
    QAction* act = new QAction(QIcon(iconurl), text, this);
    act->setObjectName(objName);
    IconManager::apply(act, objName);
    return act;
}

QAction* MainWindow::createAction(const QString& text, const QString& iconurl)
{
    return new QAction(QIcon(iconurl), text, this);
}

// ========================================================================
// 文件 — 按传感器类型打开SAR产品
// ========================================================================
void MainWindow::createCategoryFile(SARibbonCategory* page)
{
    SARibbonPanel* pnlSensor = page->addPanel(QStringLiteral("打开SAR传感器影像"));

    QAction* actOpenS1 = createAction(QStringLiteral("Sentinel-1\n(SLC/GRD)"),
                                       ":/icon/icon/folder-star.svg", "actOpenS1");
    pnlSensor->addLargeAction(actOpenS1);
    connect(actOpenS1, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getOpenFileName(this,
            QStringLiteral("选择 Sentinel-1 产品"),
            QString(),
            QStringLiteral("Sentinel-1 产品 (*.zip *.SAFE);;"
                           "Burst 提取工件 (*.tif);;"
                           "所有文件 (*.*)"));
        if (path.isEmpty()) return;

        emit sarProductOpenRequested(path);
    });

    QAction* actOpenNisar = createAction(QStringLiteral("NISAR\n(L/S-band)"),
                                          ":/icon/icon/folder-checkmark.svg", "actOpenNisar");
    pnlSensor->addLargeAction(actOpenNisar);
    connect(actOpenNisar, &QAction::triggered, this, [this]() {
        QString file = nisar68::open(this);
        if(QFileInfo(file).fileName().compare("report.json",Qt::CaseInsensitive)==0){
            try{file=nisar68::catalog(file);}
            catch(const std::exception& e){QMessageBox::warning(this,"NISAR",QString::fromUtf8(e.what()));return;}
        }
        if (!file.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({file});
    });

    QAction* actOpenAlos = createAction(QStringLiteral("ALOS-1/2/4\n(PALSAR)"),
                                         ":/icon/icon/folder-table.svg", "actOpenAlos");
    pnlSensor->addLargeAction(actOpenAlos);
    connect(actOpenAlos, &QAction::triggered, this, [this]() {
        QMenu menu(this);
        auto first=menu.addMenu("ALOS-1 · PALSAR");
        auto zip=first->addAction("打开 L1.1 ZIP…");
        auto process=first->addAction("InSAR 处理与七景核验…");
        auto second=menu.addAction("ALOS-2 · PALSAR-2");
        auto fourth=menu.addAction("ALOS-4 · PALSAR-3");
        auto selected=menu.exec(QCursor::pos());
        if(!selected || !mLayerPanel)return;
        QString path;
        if(selected==zip || selected==process)
            path=alosui::open(this,selected==process);
        else if(selected==second || selected==fourth)
            path=QFileDialog::getExistingDirectory(this,selected==second?
                QStringLiteral("选择 ALOS-2 CEOS 产品目录"):QStringLiteral("选择 ALOS-4 CEOS 产品目录"));
        if(!path.isEmpty())emit mLayerPanel->layerAddRequested({path});
    });

    QAction* actOpenTsx = createAction(QStringLiteral("TerraSAR-X\n(TDX/PAZ)"),
                                        ":/icon/icon/file.svg", "actOpenTsx");
    pnlSensor->addLargeAction(actOpenTsx);
    connect(actOpenTsx, &QAction::triggered, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择 TerraSAR-X 产品目录"));
        if (!dir.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({dir});
    });

    QAction* actOpenGf3 = createAction(QStringLiteral("高分三号\n(C-band)"),
                                        ":/icon/icon/Align-Center.svg", "actOpenGf3");
    pnlSensor->addLargeAction(actOpenGf3);
    connect(actOpenGf3, &QAction::triggered, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("选择高分三号产品目录"));
        if (!dir.isEmpty() && mLayerPanel)
            emit mLayerPanel->layerAddRequested({dir});
    });

    SARibbonPanel* pnlGeneral = page->addPanel(QStringLiteral("通用"));

    QAction* actAddRaster = createAction(QStringLiteral("添加通用\n栅格图层"),
                                          ":/icon/icon/save.svg", "actAddRaster");
    pnlGeneral->addLargeAction(actAddRaster);
    connect(actAddRaster, &QAction::triggered, this, [this]() {
        if (mLayerPanel)
            mLayerPanel->onAddLayer();
    });

    QAction* actOpenQsar = createAction(QStringLiteral("打开QSAR\n产品"),
                                         ":/icon/icon/presentationFile.svg", "actOpenQsar");
    pnlGeneral->addLargeAction(actOpenQsar);
    auto libraryAction=createAction(QStringLiteral("QSAR\n成果库"), ":/icon/icon/folder-stats.svg","actQsarLibrary");
    pnlGeneral->addLargeAction(libraryAction);
    connect(libraryAction,&QAction::triggered,this,[this]{
        auto paths=qsarCatalog::choose(this);
        if(mLayerPanel)for(const auto& path:paths)emit mLayerPanel->layerAddRequested({path});
    });
    connect(actOpenQsar, &QAction::triggered, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this,
            QStringLiteral("选择 QSAR 产品文件"),
            QString(),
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
    auto inventory=createAction(tr("SLC / GRD\n元数据核查"),":/icon/icon/folder-table.svg","actS1Inventory");
    pnlMeta->addLargeAction(inventory);
    connect(inventory,&QAction::triggered,this,[this]{s1meta::show(this);});
    connect(actMeta, &QAction::triggered, this, &MainWindow::onShowAnnotationDialog);
}

void MainWindow::createQuickAccessBar()
{
    SARibbonBar* bar = ribbonBar();
    if (!bar) return;
    SARibbonQuickAccessBar* qab = bar->quickAccessBar();
    if (!qab) return;
    qab->addAction(createAction(QStringLiteral("保存"), ":/icon/icon/save.svg", "actSave"));
    qab->addAction(createAction(QStringLiteral("撤销"), ":/icon/icon/undo.svg", "actUndo"));
    qab->addAction(createAction(QStringLiteral("重做"), ":/icon/icon/redo.svg", "actRedo"));
}

void MainWindow::createRightButtonGroup()
{
    SARibbonBar* bar = ribbonBar();
    if (!bar) return;
    SARibbonButtonGroupWidget* group = bar->rightButtonGroup();
    if (!group) return;
    QAction* actHelp = createAction(QStringLiteral("帮助"), ":/icon/icon/help.svg", "actHelp");
    group->addAction(actHelp);
    connect(actHelp, &QAction::triggered, this, &MainWindow::onActionHelpTriggered);
}

// ========================================================================
// 影像配准
// ========================================================================
void MainWindow::createCategoryRegistration(SARibbonCategory* page)
{
    // ── Panel 1: 影像选择 ──
    SARibbonPanel* pnlIO = page->addPanel(QStringLiteral("影像选择"));

    QAction* actMaster = createAction(QStringLiteral("主产品\n(点击选择)"),
                                       ":/icon/icon/save.svg", "actMaster");
    pnlIO->addLargeAction(actMaster);
    connect(actMaster, &QAction::triggered, this, [this]() {
        if (!mAppController) return;
        QMenu* menu = mAppController->buildProductMenu(true);
        menu->exec(mapToGlobal(QPoint(width() / 4, height() / 3)));
        menu->deleteLater();
    });

    mLblMasterInfo = new QLabel(QStringLiteral("主: 未选择"), this);
    mLblMasterInfo->setWordWrap(true);
    mLblMasterInfo->setMaximumHeight(36);
    pnlIO->addSmallWidget(mLblMasterInfo);

    QAction* actSlave = createAction(QStringLiteral("辅产品\n(点击选择)"),
                                      ":/icon/icon/Align-Left.svg", "actSlave");
    pnlIO->addLargeAction(actSlave);
    connect(actSlave, &QAction::triggered, this, [this]() {
        if (!mAppController) return;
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

    QAction* actExecReg = createAction(QStringLiteral("运行配准"),
                                        ":/icon/icon/folder-cog.svg", "actExecReg");
    pnlExec->addLargeAction(actExecReg);
    connect(actExecReg, &QAction::triggered, this, [this]() {
        if (mRegParams.masterProductPath.isEmpty()
            || mRegParams.slaveProductPath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"),
                QStringLiteral("请先选择主影像和辅影像"));
            return;
        }
        RegistrationParams p = collectRegParams();
        mMonitorPanel->appendLog(
            QStringLiteral("影像配准已启动...\n  主: %1\n  辅: %2")
                .arg(mRegParams.masterDisplayName,
                     mRegParams.slaveDisplayName),
            "#4A90D9");
        emit registrationRunRequested(p);
    });

    QAction* actAdvReg = createAction(QStringLiteral("配准设置"),
                                       ":/icon/icon/layout.svg", "actAdvReg");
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

    QAction* actBaseline = createAction(QStringLiteral("基线估算"),
                                         ":/icon/icon/redo.svg", "actBaseline");
    pnlExec->addSmallAction(actBaseline);
    connect(actBaseline, &QAction::triggered, this, [this]() {
        if (mRegParams.masterProductPath.isEmpty()
            || mRegParams.slaveProductPath.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"),
                QStringLiteral("请先选择主产品和辅产品"));
            return;
        }
        emit baselineEstimateRequested();
    });

    auto orbitPanel=page->addPanel(tr("轨道"));
    auto settings=createAction(tr("轨道设置"),":/icon/icon/layout.svg","actOrbitSettings");
    orbitPanel->addSmallAction(settings);
    connect(settings,&QAction::triggered,this,[this](){
        auto options=auxdata::Settings::load();
        QDialog dialog(this);
        dialog.setWindowTitle(tr("Sentinel-1 轨道设置"));
        QFormLayout layout(&dialog);
        QLineEdit cache(options.cache);
        cache.setMinimumWidth(420);
        QPushButton choose(tr("选择目录"));
        layout.addRow(&choose,&cache);
        connect(&choose,&QPushButton::clicked,&dialog,[&](){
            auto dir=QFileDialog::getExistingDirectory(&dialog,tr("选择 POEORB 和 RESORB 的上级目录"),cache.text());
            if(!dir.isEmpty())cache.setText(dir);
        });
        QCheckBox offline(tr("仅使用本地轨道（离线）"));
        QCheckBox res(tr("精密轨道不齐时允许主辅均使用 RESORB"));
        QCheckBox annotation(tr("无可用轨道对时允许主辅均回退产品内置轨道"));
        offline.setChecked(options.offline);res.setChecked(options.res);annotation.setChecked(options.annotation);
        layout.addRow(&offline);layout.addRow(&res);layout.addRow(&annotation);
        layout.addRow(new QLabel(tr("默认先检查缓存和影像旁的 POEORB，缺失时访问 ASF。设置在下次任务生效。")));
        QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        layout.addRow(&buttons);
        connect(&buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        connect(&buttons,&QDialogButtonBox::accepted,&dialog,[&](){
            auto dir=QDir::fromNativeSeparators(cache.text().trimmed());
            if(!QDir::isAbsolutePath(dir)||(!offline.isChecked()&&!QDir().mkpath(dir))){
                QMessageBox::warning(&dialog,tr("轨道缓存"),tr("请指定有效的绝对路径并检查写入权限。"));return;
            }
            auxdata::Settings{QDir::cleanPath(dir),offline.isChecked(),res.isChecked(),annotation.isChecked()}.save();
            dialog.accept();
        });
        dialog.exec();
    });
    auto stop=createAction(tr("取消配准或基线"),":/icon/icon/redo.svg","actOrbitCancel");
    orbitPanel->addSmallAction(stop);
    connect(stop,&QAction::triggered,this,[this](){
        if(mAppController&&mAppController->registrationService())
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


// ── 干涉图参数回写Ribbon ──
void MainWindow::applyIfgParamsToRibbon(const InterferogramParams& p)
{
    if (mIfgRgSpin) mIfgRgSpin->setValue(p.rangeLooks);
    if (mIfgAzSpin) mIfgAzSpin->setValue(p.azimuthLooks);
}

// ── 更新主/辅影像选择标签 ──
void MainWindow::updateImageSelectionLabel(QLabel* label, const QString& path)
{
    QString text = label == mLblMasterInfo ? QStringLiteral("主: ") : QStringLiteral("辅: ");
    QFileInfo fi(path);
    QString name = fi.fileName();
    if (name.isEmpty()) name = path.section('/', -1);
    text += name;
    label->setText(text);
    label->setToolTip(path);
    label->repaint();
}

// ========================================================================
// 干涉图生成
// ========================================================================
void MainWindow::createCategoryInterferogram(SARibbonCategory* page)
{
    SARibbonPanel* pnlIfg = page->addPanel(QStringLiteral("干涉参数"));
    mIfgRgSpin = new QSpinBox(this); mIfgRgSpin->setRange(1, 32); mIfgRgSpin->setValue(20);
    mIfgRgSpin->setPrefix(QStringLiteral("Rg: "));
    pnlIfg->addSmallWidget(mIfgRgSpin);
    mIfgAzSpin = new QSpinBox(this); mIfgAzSpin->setRange(1, 32); mIfgAzSpin->setValue(4);
    mIfgAzSpin->setPrefix(QStringLiteral("Az: "));
    pnlIfg->addSmallWidget(mIfgAzSpin);

    auto prefilter=new QCheckBox(tr("生成时用 Goldstein"),this);
    prefilter->setChecked(true);pnlIfg->addSmallWidget(prefilter);
    SARibbonPanel* pnlFlat = page->addPanel(QStringLiteral("平地效应"));
    QComboBox* refCombo = new QComboBox(this);
    refCombo->addItems({QStringLiteral("椭球面"), QStringLiteral("外部 DEM"), QStringLiteral("不补偿")});
    connect(refCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index){
        mIfgParams.enableFlatEarth = index != 2;
        mIfgParams.enableDifferential = index == 1;
    });
    pnlFlat->addSmallWidget(refCombo);

    SARibbonPanel* pnlDiff = page->addPanel(QStringLiteral("差分干涉"));
    QAction* actDem = createAction(QStringLiteral("DEM文件"), ":/icon/icon/save.svg", "actDemDiff");
    pnlDiff->addLargeAction(actDem);
    connect(actDem, &QAction::triggered, this, [this]() {
        QString f = QFileDialog::getOpenFileName(this,
            QStringLiteral("选择DEM文件"), QString(),
            QStringLiteral("DEM文件 (*.tif *.tiff *.dem);;所有文件 (*.*)"));
        if (!f.isEmpty()){
            mIfgParams.demPath=f;
            mIfgParams.terrainProfile=TerrainProfile{};
            TerrainProfile::load(f,mIfgParams.terrainProfile);
        }
    });

    SARibbonPanel* pnlExec = page->addPanel(QStringLiteral("执行"));
    QAction* actExecIfg = createAction(QStringLiteral("生成干涉图"),
                                        ":/icon/icon/folder-cog.svg", "actExecIfg");
    pnlExec->addLargeAction(actExecIfg);
    connect(actExecIfg, &QAction::triggered, this, [this,prefilter]() {
        mIfgParams.prefilter=prefilter->isChecked();
        mIfgParams.rangeLooks = mIfgRgSpin->value();
        mIfgParams.azimuthLooks = mIfgAzSpin->value();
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
    connect(actAdvIfg, &QAction::triggered, this, [this,refCombo]() {
        InterferogramDialog dlg(this);
        mIfgParams.rangeLooks = mIfgRgSpin->value();
        mIfgParams.azimuthLooks = mIfgAzSpin->value();
        dlg.setParams(mIfgParams);
        if (dlg.exec() == QDialog::Accepted) {
            mIfgParams = dlg.params();
            refCombo->setCurrentIndex(mIfgParams.enableDifferential ? 1 : mIfgParams.enableFlatEarth ? 0 : 2);
            applyIfgParamsToRibbon(mIfgParams);
        }
    });
}

// ========================================================================
// 滤波与解缠
// ========================================================================
void MainWindow::createCategoryFilterUnwrap(SARibbonCategory* page)
{
    // ── Panel 1: 输入产品 (Product 驱动: 选干涉产品 qsar) ──
    SARibbonPanel* pnlInput = page->addPanel(QStringLiteral("输入产品"));
    QAction* actPickIfg = createAction(QStringLiteral("干涉或滤波\n选择产品"),
                                        ":/icon/icon/folder-stats.svg", "actPickIfg");
    pnlInput->addLargeAction(actPickIfg);
    connect(actPickIfg, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择干涉图或滤波产品 (qsar)"),
            QString(), QStringLiteral("QSAR 产品 (*.qsar)"));
        if (path.isEmpty()) return;
        auto kind=stage::read(path)["productType"].toString();
        if(kind=="NISAR_RUNW"||kind=="NISAR_GUNW"){
            QMessageBox::warning(this,tr("输入"),tr("该产品已经解缠，请选择 NISAR RIFG 的 nisar.qsar"));return;
        }
        if(kind=="NISAR_RIFG"){
            mUnwrapMethodCombo->setCurrentIndex(2);
            mSolver646->setCurrentIndex(0);
        }
        if(kind!="Interferogram"&&kind!="FilteredPhase"&&kind!="NISAR_RIFG"){QMessageBox::warning(this,tr("输入"),tr("请选择干涉或滤波产品"));return;}
        if(kind=="FilteredPhase"){
            mUnwrapMethodCombo->setCurrentIndex(1);
            if(!nisar14::info(path).isEmpty())mSolver646->setCurrentIndex(0);
        }
        mFilterProductLabel->setToolTip(path);
        mFilterUnwrapParams.inputProductId = path;
        mFilterProductLabel->setText(
            QStringLiteral("输入: %1").arg(QFileInfo(path).dir().dirName()));
        // 从产品自描述刷新极化列表 (Product 驱动, 不硬编码; 默认全部极化)
        if (mAppController) {
            if(!mAppController->productManager()->registerProduct(path))return;
            InterferogramProduct prod =
                mAppController->productManager()->interferogram(path);
            const auto pols = prod.polarizations();
            if (!pols.isEmpty()) {
                mFilterPolCombo->clear();
                mFilterPolCombo->addItem(QStringLiteral("全部极化"));
                mFilterPolCombo->addItems(pols);
                mFilterPolCombo->setCurrentIndex(kind=="NISAR_RIFG"?1:pols.contains("VV")?pols.indexOf("VV")+1:0);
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
    auto exportQA=createAction(tr("导出质量包"),":/icon/icon/folder-stats.svg","exportQA647");
    pnlInput->addSmallAction(exportQA);
    connect(exportQA,&QAction::triggered,this,[this](){
        QStringList files;
        do{
            auto f=QFileDialog::getOpenFileName(this,tr("选择任务产品或质量报告"),{},tr("成果 (*.qsar *.json)"));
            if(f.isEmpty())return;
            files<<f;
        }while(QMessageBox::question(this,tr("整合质量报告"),tr("继续添加另一个阶段或对照组？选择否立即导出。"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes);
        try{QMessageBox::information(this,tr("质量包已生成"),stage::archive(files.first(),files));}
        catch(const std::exception& e){QMessageBox::warning(this,tr("导出失败"),QString::fromUtf8(e.what()));}
    });
    auto transfer=createAction(tr("复制产品"),":/icon/icon/save.svg","portable649");
    pnlInput->addSmallAction(transfer);
    connect(transfer,&QAction::triggered,this,[this](){
        auto f=QFileDialog::getOpenFileName(this,tr("选择要复制的产品"),{},tr("产品 (filtered.qsar unwrapped.qsar geocoded.qsar displacement.qsar)"));
        if(f.isEmpty())return;
        auto dest=QFileDialog::getExistingDirectory(this,tr("选择目标位置（复制当前阶段、报告和雷达定位表）"));
        if(dest.isEmpty())return;
        try{QMessageBox::information(this,tr("复制完成"),stage::portable(f,dest));}
        catch(const std::exception& e){QMessageBox::warning(this,tr("复制失败"),QString::fromUtf8(e.what()));}
    });
    auto cleanup=createAction(tr("清理成果"),":/icon/icon/folder-stats.svg","cleanup648");
    pnlInput->addSmallAction(cleanup);
    connect(cleanup,&QAction::triggered,this,[this](){
        auto f=QFileDialog::getOpenFileName(this,tr("选择未使用的地理编码成果或已完成的解缠产品"),{},tr("产品 (geocoded.qsar unwrapped.qsar)"));
        if(f.isEmpty())return;
        QFileInfo info(f);QDir dir=info.dir();auto root=stage::read(f);
        QStringList paths;
        if(!info.isSymLink()&&!QFileInfo(dir.absolutePath()).isSymLink()&&root["format"].toString()=="QSAR-1.0"){
            const auto runInfo=productdir::origin(f);
            const bool namedS1=runInfo["sensor"].toString()=="S1"&&runInfo["directory"].toString()==dir.dirName();
            if(info.fileName()=="geocoded.qsar"&&(dir.dirName().startsWith("S1_GEO_")||(namedS1&&runInfo["stage"].toString()=="06_GEOCODE"))&&root["productType"].toString()=="GeocodedPhase"){
                QStringList allow{"geocoded.qsar","geocoded_quality.json"};if(namedS1)allow<<"processing.json";
                for(auto b:root["bands"].toArray())allow<<b.toObject()["file"].toString();
                bool ok=true;
                for(auto e:dir.entryInfoList(QDir::NoDotAndDotDot|QDir::AllEntries|QDir::Hidden|QDir::System))
                    if(!e.isFile()||e.isSymLink()||!allow.contains(e.fileName()))ok=false;
                if(ok)paths<<dir.absolutePath();
            }else if(info.fileName()=="unwrapped.qsar"&&(dir.dirName().startsWith("S1_UNW_")||(namedS1&&runInfo["stage"].toString()=="05_UNWRAP"))&&dir.exists("unwrap_quality.json")){
                for(auto n:{"phase.bin","mask.bin","corr.bin","cc.bin","result.bin"}){
                    QFileInfo e(dir.filePath(n));if(e.isFile()&&!e.isSymLink())paths<<e.absoluteFilePath();
                }
            }
        }
        if(paths.isEmpty()){QMessageBox::information(this,tr("清理"),tr("没有可清理的缓存，或目录包含其他文件。"));return;}
        qint64 bytes=0;
        for(auto path:paths){
            if(QFileInfo(path).isDir()){
                for(auto e:QDir(path).entryInfoList(QDir::Files|QDir::Hidden))bytes+=e.size();
            }else bytes+=QFileInfo(path).size();
        }
        if(QMessageBox::warning(this,tr("移至回收站 · %1 MiB").arg(bytes/1048576.,0,'f',2),tr("请确认产品已从图层移除、无任务或工程引用。目录将整组移至回收站。继续？\n%1").arg(paths.join("\n")),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        for(auto path:paths)if(!QFile::moveToTrash(path)){
            QMessageBox::warning(this,tr("无法移至回收站"),path);return;
        }
        QMessageBox::information(this,tr("清理"),tr("已移至回收站。"));
    });
    SARibbonPanel* pnlFilt = page->addPanel(QStringLiteral("滤波"));
    mFilterMethodCombo = new QComboBox(this);
    mFilterMethodCombo->addItems({QStringLiteral("Goldstein")});
    mFilterMethodCombo->setCurrentIndex(0);
    pnlFilt->addSmallWidget(mFilterMethodCombo);
    mFilterAlphaSpin = new QDoubleSpinBox(this);
    mFilterAlphaSpin->setRange(0.1, 1.0); mFilterAlphaSpin->setSingleStep(0.1);
    mFilterAlphaSpin->setValue(mFilterUnwrapParams.filter.goldsteinAlpha);
    mFilterAlphaSpin->setPrefix(QStringLiteral("α: "));
    pnlFilt->addSmallWidget(mFilterAlphaSpin);
    mFilterWinSpin = new QSpinBox(this);
    mFilterWinSpin->setRange(8, 256); mFilterWinSpin->setValue(32);
    mFilterWinSpin->setPrefix(QStringLiteral("窗口: "));
    pnlFilt->addSmallWidget(mFilterWinSpin);

    // ── Panel 3: 质量引导解缠 ──
    SARibbonPanel* pnlUnwrap = page->addPanel(QStringLiteral("相位解缠"));
    mUnwrapMethodCombo = new QComboBox(this);
    mUnwrapMethodCombo->addItems({QStringLiteral("地图 · 复用产品相位"), QStringLiteral("雷达 · 已滤波"),QStringLiteral("雷达 · 重新滤波并解缠"),QStringLiteral("雷达 · 仅滤波")});
    pnlUnwrap->addSmallWidget(mUnwrapMethodCombo);
    mSolver646=new QComboBox(this);
    mSolver646->addItems({"SNAPHU · DEFO","质量引导"});
    pnlUnwrap->addSmallWidget(mSolver646);
    auto syncGrid=[this](int index){
        mSolver646->setEnabled(index!=3);
        if(mCohSpin)mCohSpin->setEnabled(index!=3);
        mFilterMethodCombo->setEnabled(index>=2);
        mFilterAlphaSpin->setEnabled(index>=2);
        mFilterWinSpin->setEnabled(index>=2);
    };
    connect(mUnwrapMethodCombo,QOverload<int>::of(&QComboBox::currentIndexChanged),this,syncGrid);
    syncGrid(0);
    mCohSpin = new QDoubleSpinBox(this);
    mCohSpin->setRange(0, 1); mCohSpin->setSingleStep(0.05);
    mCohSpin->setValue(mFilterUnwrapParams.unwrap.coherenceThreshold);
    mCohSpin->setPrefix(QStringLiteral("相干: "));
    pnlUnwrap->addSmallWidget(mCohSpin);

    // ── Panel 4: 执行 ──
    SARibbonPanel* pnlExec = page->addPanel(QStringLiteral("执行"));
    QAction* actExecFW = createAction(QStringLiteral("运行滤波解缠"),
                                       ":/icon/icon/folder-cog.svg", "actExecFW");
    pnlExec->addLargeAction(actExecFW);
    auto cancel646=createAction(QStringLiteral("取消任务"),":/icon/icon/layout.svg","cancel646");
    pnlExec->addSmallAction(cancel646);
    auto swipe14=createAction(tr("滤波卷帘与剖面"),":/icon/icon/layout.svg","nisarSwipe14");
    pnlExec->addSmallAction(swipe14);
    connect(swipe14,&QAction::triggered,this,[this]{nisar14::swipe(this);});
    connect(cancel646,&QAction::triggered,this,&MainWindow::cancelFilterUnwrap);
    connect(actExecFW, &QAction::triggered, this, [this]() {
        FilterUnwrapParams p = collectFilterUnwrapParams();
        const int fft=p.filter.goldsteinWindowSize;
        if(p.unwrap.mode>=2 && (fft&(fft-1))){
            QMessageBox::warning(this,tr("滤波设置"),tr("FFT 窗口请选择 8、16、32、64、128 或 256"));return;
        }
        if (p.inputProductId.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("提示"),
                QStringLiteral("请先选择干涉图或滤波产品 (qsar)"));
            return;
        }
        p.filter.rifgWindow={};p.filter.looksWindow={};p.filter.rifgAmplitude=false;p.unwrap.nisarWindow={};
        if(!nisar14::choose(this,p.inputProductId,p.filter,p.unwrap))return;
        mMonitorPanel->appendLog(QStringLiteral("滤波与解缠已启动..."), "#4A90D9");
        emit filterUnwrapRunRequested(p);
    });
    QAction* actAdvFW = createAction(QStringLiteral("高级参数"), ":/icon/icon/layout.svg", "actAdvFW");
    pnlExec->addSmallAction(actAdvFW);
    connect(actAdvFW, &QAction::triggered, this, [this]() {
        mFilterUnwrapParams=collectFilterUnwrapParams();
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
            ? QString() : mFilterPolCombo->currentText();
    }
    p.filter.goldsteinAlpha=mFilterAlphaSpin->value();
    p.filter.goldsteinWindowSize=mFilterWinSpin->value();
    p.unwrap.mode=mUnwrapMethodCombo->currentIndex();
    p.unwrap.snaphu=mSolver646->currentIndex()==0;
    p.unwrap.mapGrid=p.unwrap.mode==0;
    p.unwrap.coherenceThreshold = mCohSpin->value();
    return p;
}

void MainWindow::applyFilterUnwrapParamsToRibbon(const FilterUnwrapParams& p)
{
    mFilterAlphaSpin->setValue(p.filter.goldsteinAlpha);
    mFilterWinSpin->setValue(p.filter.goldsteinWindowSize);
    mUnwrapMethodCombo->setCurrentIndex(p.unwrap.mode);
    mCohSpin->setValue(p.unwrap.coherenceThreshold);
}

// ========================================================================
// 地理编码
// ========================================================================
#include "ui/SpatialControls.h"
void MainWindow::initSpatialActions(){
    auto change=createAction(tr("设置画布 EPSG"),":/icon/icon/layout.svg","actTerrainCrs");
    auto projectCrs=createAction(tr("设置工程 EPSG"),":/icon/icon/layout.svg","actProjectCrs");
    auto follow=createAction(tr("画布跟随工程"),":/icon/icon/layout.svg","actFollowProject");
    mProjectAction=projectCrs;mCanvasAction=change;mFollowAction=follow;
    change->setToolTip(tr("独立设置画布，不改变工程和产品坐标系"));
    follow->setToolTip(tr("恢复跟随工程坐标系，保留当前地理中心"));
    auto chooseCrs=[this](bool project){
        if(!mAppController)return;
        auto current=project?QgsProject::instance()->crs():mMapCanvasWidget->mapCanvas()->mapSettings().destinationCrs();
        int code=current.authid().startsWith("EPSG:")?current.authid().mid(5).toInt():0;
        bool ok=false;
        code=QInputDialog::getInt(this,project?tr("工程坐标系"):tr("独立画布坐标系"),
            tr("水平 EPSG 代码"),code>0?code:4326,1,999999,1,&ok);
        if(!ok)return;
        if(project)mAppController->setProjectEpsg(code);
        else mAppController->setCanvasEpsg(code);
    };
    connect(change,&QAction::triggered,this,[chooseCrs]{chooseCrs(false);});
    connect(projectCrs,&QAction::triggered,this,[chooseCrs]{chooseCrs(true);});
    connect(follow,&QAction::triggered,this,[this]{if(mAppController)mAppController->followProject();});

}

void MainWindow::addSpatialActions(SARibbonPanel* panel){
    panel->addSmallAction(mProjectAction);
    panel->addSmallAction(mCanvasAction);
    panel->addSmallAction(mFollowAction);
}

void MainWindow::showOutputGrid(const QString& file,const QJsonObject& report){
    auto rows=spatial::outputRows(report);
    for(int i=0;i<3;++i){
        if(!mGridRows[i])continue;
        mGridRows[i]->setText(rows.at(i));
        mGridRows[i]->setToolTip(file+"\n"+rows.join("\n"));
    }
}

void MainWindow::createCategoryGeocoding(SARibbonCategory* page)
{
    auto panel=page->addPanel(QStringLiteral("距离多普勒定位"));
    auto run=createAction(QStringLiteral("雷达解缠相位\n地理编码"),":/icon/icon/folder-cog.svg","actExecGeo");
    panel->addLargeAction(run);
    panel->addSmallWidget(new QLabel(QStringLiteral("沿用父干涉产品的轨道、地形与输出格网"),this));
    panel->addSmallWidget(new QLabel(QStringLiteral("分类波段最近邻 · 输出多波段 QSAR"),this));
    auto smooth=new QComboBox(this);
    smooth->addItem(tr("相位 · 最近邻"),false);
    smooth->addItem(tr("相位 · 同连通域双线性（无效邻域回退最近邻）"),true);
    smooth->setToolTip(tr("双线性需要匹配的雷达偏移表。分类波段固定使用最近邻。"));
    panel->addSmallWidget(smooth);
    addSpatialActions(page->addPanel(tr("空间参考")));
    auto gridPanel=page->addPanel(tr("当前输出格网（只读）"));
    const QStringList defaults{tr("输出 CRS  继承父产品"),tr("格网  继承定位表"),tr("间距  继承定位表")};
    for(int i=0;i<3;++i){
        auto label=mGridRows[i]=new QLabel(defaults.at(i),this);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        gridPanel->addSmallWidget(label);
    }
    connect(run,&QAction::triggered,this,[this,smooth](){
        auto path=QFileDialog::getOpenFileName(this,tr("选择雷达网格解缠相位"),{},tr("解缠相位 (*_unw_phase.tif)"));
        if(mAppController && !path.isEmpty())mAppController->geocodeRadar(path,smooth->currentData().toBool());
    });
}

// ========================================================================
// 形变分析 (新增)
// ========================================================================
#include "ui/Deformation/ProfileDock.h"
#include "ui/Deformation/RegionDock.h"
#include "ui/Deformation/AsfDock.h"
void MainWindow::createCategoryDeformation(SARibbonCategory* page)
{
    auto panel=page->addPanel(tr("视线向相对位移"));
    auto run=createAction(tr("计算 LOS\n位移"),":/icon/icon/folder-cog.svg","actExecDef");
    panel->addLargeAction(run);
    auto openLos=createAction(tr("打开 LOS 成果"),":/icon/icon/folder-star.svg","actOpenLosResult");
    auto externalLos=createAction(tr("导入外部 LOS"),":/icon/icon/folder-checkmark.svg","actImportLosTiff");
    panel->addLargeAction(openLos);panel->addLargeAction(externalLos);
    auto loadLos=[this](bool external){
        try{
            const auto file=losimport::choose(this,external);
            if(file.isEmpty())return;
            emit mLayerPanel->layerAddRequested({file});
            mMonitorPanel->appendLog(tr("LOS 成果  ")+file,"#4A90D9");
        }catch(const std::exception& e){QMessageBox::warning(this,"打开 LOS 成果",QString::fromUtf8(e.what()));}
    };
    connect(openLos,&QAction::triggered,this,[loadLos]{loadLos(false);});
    connect(externalLos,&QAction::triggered,this,[loadLos]{loadLos(true);});
    losLegend=new LosLegend;
    panel->addLargeWidget(losLegend);
    auto dock=new losprobe::Dock(mMapCanvasWidget->mapCanvas(),this);
    addDockWidget(Qt::BottomDockWidgetArea,dock);tabifyDockWidget(mMonitorDock,dock);dock->hide();
    auto tools=page->addPanel(tr("空间查询与测量"));
    auto profiles=new losprobe::Profiles(dock,mMapCanvasWidget->mapCanvas(),this);
    addDockWidget(Qt::BottomDockWidgetArea,profiles);tabifyDockWidget(mMonitorDock,profiles);profiles->hide();
    auto profileAction=createAction(tr("形变剖面"),":/icon/icon/folder-stats.svg","actLosProfile");
    tools->addLargeAction(profileAction);
    auto diagnostics=new losprobe::AsfDock(dock,mMapCanvasWidget->mapCanvas(),this,[this](QString f){emit mLayerPanel->layerAddRequested({f});});
    openAsf=[diagnostics](QString dir){diagnostics->reopen(dir);};
 diagnostics->refresh=[this](QString dir,QJsonObject q){asfPath=dir;asfStats=q;if(!asfBand.isEmpty()&&QFileInfo(asfBand).dir()==QDir(dir))showPhaseMetadata(QString(asfBand));};
 addDockWidget(Qt::BottomDockWidgetArea,diagnostics);tabifyDockWidget(mMonitorDock,diagnostics);diagnostics->hide();
    auto asfAction=createAction(tr("ASF 差异诊断"),":/icon/icon/folder-stats.svg","actAsfDiagnostics");
    auto quality75=page->addPanel(tr("质量诊断"));
    quality75->addLargeAction(asfAction);
    auto auditAction75=createAction(tr("全流程审计"),":/icon/icon/folder-stats.svg","actAudit75");
    auto compareAction75=createAction(tr("InSAR 成果对比"),":/icon/icon/folder-stats.svg","actCompare75");
    quality75->addLargeAction(auditAction75);
    quality75->addLargeAction(compareAction75);
    connect(auditAction75,&QAction::triggered,this,[this]{audit75::AuditDialog dlg(this);dlg.exec();});
    connect(compareAction75,&QAction::triggered,this,[this]{audit75::CompareDialog dlg(this);dlg.exec();});
    connect(asfAction,&QAction::triggered,this,[this,diagnostics]{if(auto t=qobject_cast<QTabWidget*>(centralWidget()))t->setCurrentIndex(0);diagnostics->show();diagnostics->raise();});
    auto regions=new losprobe::Regions(dock,mMapCanvasWidget->mapCanvas(),this);
    addDockWidget(Qt::BottomDockWidgetArea,regions);tabifyDockWidget(mMonitorDock,regions);regions->hide();
    auto regionAction=createAction(tr("区域统计"),":/icon/icon/folder-table.svg","actLosRegions");
    tools->addLargeAction(regionAction);
    connect(regionAction,&QAction::triggered,this,[this,regions]{if(auto t=qobject_cast<QTabWidget*>(centralWidget()))t->setCurrentIndex(0);regions->show();regions->raise();});
    connect(profileAction,&QAction::triggered,this,[this,profiles]{if(auto t=qobject_cast<QTabWidget*>(centralWidget()))t->setCurrentIndex(0);profiles->start();});
    int index=0;
    for(QString label:QStringList{"点位查询","添加标注","距离测量","面积测量"}){
        int mode=index++;
        const QStringList icons={"folder-table","chinese-char","Align-Left","layout"};
        auto act=createAction(label,":/icon/icon/"+icons.at(mode)+".svg",QString("actLosProbe%1").arg(mode));
        tools->addSmallAction(act);
        connect(act,&QAction::triggered,this,[this,dock,mode]{
            if(auto tabs=qobject_cast<QTabWidget*>(centralWidget()))tabs->setCurrentIndex(0);
            dock->start(mode);
        });
    }
    connect(run,&QAction::triggered,this,[this]{
        try{
            auto path=los::dialog(this);
            if(path.isEmpty())return;
            mMonitorPanel->appendLog(tr("LOS 位移产品  ")+path,"#4CAF50");
            emit mLayerPanel->layerAddRequested({path});
        }catch(const std::exception& e){QMessageBox::warning(this,"LOS",QString::fromUtf8(e.what()));}
    });
}

void MainWindow::createCategoryWorkflow(SARibbonCategory* page)
{
    SARibbonPanel* pnl = page->addPanel(QStringLiteral("工程管理"));
    QAction* actNew = createAction(QStringLiteral("新建工程"), ":/icon/icon/file.svg", "actNewWF");
    pnl->addLargeAction(actNew);
    QAction* actSave = createAction(QStringLiteral("保存工程"), ":/icon/icon/save.svg", "actSaveWF");
    pnl->addLargeAction(actSave);
    QAction* actLoad = createAction(QStringLiteral("打开工程"), ":/icon/icon/folder-stats.svg", "actLoadWF");
    pnl->addLargeAction(actLoad);
    QAction* actRun = createAction(QStringLiteral("运行工作流"), ":/icon/icon/folder-cog.svg", "actRunWF");
    pnl->addLargeAction(actRun);
}

// ========================================================================
// 批处理
// ========================================================================
void MainWindow::createCategoryBatch(SARibbonCategory* page)
{
    SARibbonPanel* pnlTask = page->addPanel(QStringLiteral("像对管理"));
    QAction* actAdd = createAction(QStringLiteral("添加像对"), ":/icon/icon/save.svg", "actAddPair");
    pnlTask->addLargeAction(actAdd);
    QAction* actImport = createAction(QStringLiteral("导入列表"), ":/icon/icon/folder-stats.svg", "actImportList");
    pnlTask->addLargeAction(actImport);
    QAction* actRemove = createAction(QStringLiteral("移除"), ":/icon/icon/delete.svg", "actRemoveBatch");
    pnlTask->addSmallAction(actRemove);
    QAction* actClear = createAction(QStringLiteral("清空队列"), ":/icon/icon/disable.svg", "actClearBatch");
    pnlTask->addSmallAction(actClear);

    SARibbonPanel* pnlControl = page->addPanel(QStringLiteral("执行控制"));
    QAction* actStartBatch = createAction(QStringLiteral("开始全部"), ":/icon/icon/folder-cog.svg", "actStartBatch");
    pnlControl->addLargeAction(actStartBatch);
    QAction* actPause = createAction(QStringLiteral("暂停"), ":/icon/icon/disable.svg", "actPause");
    pnlControl->addSmallAction(actPause);
    QAction* actResume = createAction(QStringLiteral("继续"), ":/icon/icon/undo.svg", "actResume");
    pnlControl->addSmallAction(actResume);
    QAction* actCancelBatch = createAction(QStringLiteral("取消"), ":/icon/icon/delete.svg", "actCancelBatch");
    pnlControl->addSmallAction(actCancelBatch);
    QAction* actRetry = createAction(QStringLiteral("重试"), ":/icon/icon/redo.svg", "actRetry");
    pnlControl->addSmallAction(actRetry);

    SARibbonPanel* pnlReport = page->addPanel(QStringLiteral("报告"));
    QAction* actReport = createAction(QStringLiteral("导出报告"), ":/icon/icon/file.svg", "actReport");
    pnlReport->addLargeAction(actReport);
    QAction* actDetail = createAction(QStringLiteral("详细面板"), ":/icon/icon/layout.svg", "actDetail");
    pnlReport->addLargeAction(actDetail);
}

// ========================================================================
// 工具
// ========================================================================
#include "ui/ComputePanel.h"
void MainWindow::createCategoryTools(SARibbonCategory* page)
{
    SARibbonPanel* pnlData = page->addPanel(QStringLiteral("数据工具"));
    auto resources=createAction(QStringLiteral("计算资源设置"),":/icon/icon/layout.svg","actComputeSettings");
    pnlData->addLargeAction(resources);
    connect(resources,&QAction::triggered,this,[this]{compute::settings(this);});
    QAction* actBurstExtract = createAction(QStringLiteral("Burst\n提取"), ":/icon/icon/layout.svg", "actBurstExtract");
    pnlData->addLargeAction(actBurstExtract);
    connect(actBurstExtract, &QAction::triggered, this, [this]() {
        BurstExtractDialog dlg(this);
        connect(&dlg,&BurstExtractDialog::extracted,this,[this](QString path){mMonitorPanel->appendLog("Burst  "+path,"#4CAF50");emit mLayerPanel->layerAddRequested({path});});
        dlg.exec();
    });
}

// ========================================================================
// Slots
// ========================================================================
void MainWindow::onActionHelpTriggered()
{
    QMessageBox::about(this, QStringLiteral("关于"),
        QStringLiteral("InSAR数据处理系统 v0.1\nQt + QGIS + SARibbon\n\n"
                       "功能模块：影像配准 | 干涉图生成 | 滤波与解缠 | 地理编码 | 形变分析\n"
                       "可选模块：工作流设计器 | 批处理引擎"));
}

void MainWindow::onUndoActionTriggered()
{
    mMonitorPanel->appendLog(QStringLiteral("撤销"), "#888888");
}

void MainWindow::onRedoActionTriggered()
{
    mMonitorPanel->appendLog(QStringLiteral("重做"), "#888888");
}

void MainWindow::onSearchEditorEditingFinished()
{
    QString text = mSearchEditor ? mSearchEditor->text() : QString();
    if (!text.isEmpty())
        mMonitorPanel->appendLog(QStringLiteral("搜索: %1").arg(text), "#888888");
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if(!mAppController){event->accept();return;}
    if(property("exitFinalizing").toBool()){event->ignore();return;}
    if(!insar::canClose(this,event,[this]{
        if(mOverviewWidget)mOverviewWidget->stopForExit();
        for(auto w:findChildren<QWidget*>()){
            if(auto stats=dynamic_cast<terrain::TerrainStatsView*>(w))stats->cancelForExit();
            if(auto regions=dynamic_cast<losprobe::Regions*>(w))regions->cancelForExit();
            if(auto asf=dynamic_cast<losprobe::AsfDock*>(w))asf->cancelForExit();
        }
        mAppController->beginExit();
    },[this]{
        QStringList waits;
        if(mOverviewWidget&&mOverviewWidget->exitPending())waits<<tr("鹰眼渲染");
        if(mAppController&&mAppController->exitPending())waits<<tr("SAR 计算");
        int workers=insar::pendingWindowJobs(this);
        if(workers)waits<<tr("窗口任务 %1").arg(workers);
        setWindowTitle(waits.isEmpty()?tr("正在退出，释放地图资源…"):
            tr("正在退出，等待 %1…").arg(waits.join(" / ")));
        return !waits.isEmpty();
    }))return;
    setProperty("exitFinalizing",true);
    mAppController->shutdown();
    event->accept();
    QTimer::singleShot(0,qApp,&QCoreApplication::quit);
}

void MainWindow::onShowAnnotationDialog()
{
    if (!mAppController) return;

    auto products = mAppController->loadedProducts();
    if (products.isEmpty()) {
        mMonitorPanel->appendLog(QStringLiteral("请先在文件页加载 SLC 产品"), "#E67E22");
        return;
    }

    // 优先配准页选的主影像, 否则取 registry 中第一个
    QString initialKey = mRegParams.masterProductPath.isEmpty()
        ? mRegParams.masterPath : mRegParams.masterProductPath;
    if (initialKey.isEmpty() || !products.contains(initialKey))
        initialKey = products.firstKey();

    SlcMetadataDialog dlg(products, initialKey, this);
    dlg.exec();
}

