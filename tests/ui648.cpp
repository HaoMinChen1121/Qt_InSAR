#include <QApplication>
#include <QTreeWidget>
#include "ui/LayerPanel.h"
#include "ui/RadarPreview.h"
#include "domain/Stage.h"
int main(int argc,char** argv){
    QApplication a(argc,argv);if(argc!=2)return 5;
    GDALAllRegister();
    LayerPanel panel;QTabWidget tabs;tabs.addTab(new QWidget,"map");
    auto tree=panel.findChild<QTreeWidget*>();
    QTemporaryDir dir;
    QString path=dir.filePath("S1_VV_phase.tif");
    auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path.toUtf8(),10,10,1,GDT_Float32,nullptr);
    ds->GetRasterBand(1)->Fill(1);GDALClose(ds);
    QObject::connect(&panel,&LayerPanel::radarSelected,[&](QString p){radarPreview::open(&tabs,{p},[](QString){});});
    QObject::connect(&panel,&LayerPanel::layerSelectionChanged,[&](QString){tabs.setCurrentIndex(0);});
    QObject::connect(&panel,&LayerPanel::radarRemoved,[&](){radarPreview::clear(&tabs);});
    panel.onLayerLoaded("A","phase","phase","geo");
    panel.registerRadar(dir.filePath("filtered.qsar"),{path},true);
    a.processEvents();
    if(tabs.currentIndex()!=1||panel.orderedLayerIds()!=QStringList{"A"}||tabs.currentWidget()->findChild<QGraphicsView*>()->scene()->items().size()!=1)return 1;
    tree->setCurrentItem(tree->topLevelItem(1)->child(0));
    if(tabs.currentIndex()!=0)return 2;
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    if(!QMetaObject::invokeMethod(&panel,"onRemoveLayer")||tabs.count()!=1||tree->topLevelItemCount()!=1||!QFileInfo::exists(path))return 3;
    QTemporaryDir other;
    auto x=dir.filePath("report.json"),y=other.filePath("report.json");
    stage::save(x,{});stage::save(y,{});
    if(!QFile::copy(stage::archive(x,{y}),argv[1]))return 4;
    return 0;
}
