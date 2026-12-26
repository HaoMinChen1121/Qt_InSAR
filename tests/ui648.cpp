#include <QComboBox>
#include <QApplication>
#include <QTreeWidget>
#include "ui/LayerPanel.h"
#include "ui/RadarPreview.h"
#include "domain/Stage.h"
int main(int argc,char** argv){
    QApplication a(argc,argv);if(argc!=2)return 5;
    GDALAllRegister();
    LayerPanel panel;QTabWidget tabs;tabs.addTab(new QWidget,"map");
    QStackedWidget stack(&tabs);stack.setObjectName("overviewStack");stack.addWidget(new QWidget);
    tabs.resize(700,500);tabs.show();
    auto tree=panel.findChild<QTreeWidget*>();
    QTemporaryDir dir;
    QString path=dir.filePath("S1_VV_phase.tif");
    auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path.toUtf8(),1024,1024,1,GDT_Float32,nullptr);
    ds->GetRasterBand(1)->Fill(1);GDALClose(ds);
    QObject::connect(&panel,&LayerPanel::radarSelected,[&](QString p){radarPreview::open(&tabs,{p},[](QString){});});
    QObject::connect(&panel,&LayerPanel::layerSelectionChanged,[&](QString){tabs.setCurrentIndex(0);});
    QObject::connect(&panel,&LayerPanel::radarRemoved,[&](){radarPreview::clear(&tabs);});
    panel.onLayerLoaded("A","phase","phase","geo");
    panel.registerRadar(dir.filePath("filtered.qsar"),{path},true);
    a.processEvents();
    if(tabs.currentIndex()!=1||panel.orderedLayerIds()!=QStringList{"A"}||tabs.currentWidget()->findChild<QGraphicsView*>()->sceneRect().width()!=1024)return 1;
    auto view=static_cast<radarPreview::View*>(tabs.currentWidget()->findChild<QGraphicsView*>());
    if(stack.currentIndex()!=1||tabs.findChild<QComboBox*>())return 6;
    view->one();view->centerOn(600,600);a.processEvents();
    auto old=view->mapToScene(view->viewport()->rect().center());
    auto second=dir.filePath("S1_VV_coh.tif");QFile::copy(path,second);
    view->load(second);a.processEvents();
    if(view->transform().m11()!=1||QLineF(old,view->mapToScene(view->viewport()->rect().center())).length()>2)return 7;
    if(view->viewport()->grab().isNull())return 8;
    tree->setCurrentItem(tree->topLevelItem(1)->child(0));
    if(tabs.currentIndex()!=0)return 2;
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    if(!QMetaObject::invokeMethod(&panel,"onRemoveLayer")||tabs.count()!=1||tree->topLevelItemCount()!=1||!QFileInfo::exists(path))return 3;
    QMap<QString,bool> visible;
    QString active;
    QObject::connect(&panel,&LayerPanel::layerVisibilityChanged,[&](QString id,bool on){visible[id]=on;});
    QObject::connect(&panel,&LayerPanel::layerSelectionChanged,[&](QString id){active=id;});
    panel.onLayerLoaded("B","phase","phase","地理编码 B",true);
    panel.onLayerLoaded("C","reason","reason","地理编码 B",false);
    auto b=tree->topLevelItem(0);
    b->setCheckState(0,Qt::Unchecked);
    b->setCheckState(0,Qt::Checked);
    if(active!="B"||visible["C"]||!visible["B"])return 11;
    panel.soloBand(b->child(1));
    b->setCheckState(0,Qt::Unchecked);
    b->setCheckState(0,Qt::Checked);
    if(active!="C"||!visible["C"]||visible["B"])return 12;
    panel.onLayerLoaded("D","phase","phase","地理编码 D",true);
    panel.compareMaps();
    if(active!="D"||visible["C"])return 13;
    panel.compareMaps(true);
    if(!visible["C"]||visible["B"])return 14;
    QTemporaryDir other;
    auto x=dir.filePath("report.json"),y=other.filePath("report.json");
    stage::save(x,{});stage::save(y,{});
    if(!QFile::copy(stage::archive(x,{y}),argv[1]))return 4;
    return 0;
}
