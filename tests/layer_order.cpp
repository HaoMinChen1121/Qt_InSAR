#include "ui/LayerPanel.h"
#include <QApplication>
#include <QTreeWidget>
#include <cassert>
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    LayerPanel panel;
    auto* tree=panel.findChild<QTreeWidget*>();
    assert(tree);
    QStringList last;
    QObject::connect(&panel,&LayerPanel::layerOrderChanged,[&](QStringList ids){last=ids;});
    for (const QString& group:QStringList{"GRD","SLC"})
        for (const QString& band:QStringList{"VV","VH"})
            panel.onLayerLoaded(group+band,band,"Raster",group);
    auto* slc=tree->topLevelItem(0);
    slc->setExpanded(false);
    assert(panel.orderedLayerIds()==QStringList({"SLCVV","SLCVH","GRDVV","GRDVH"}));
    slc->setExpanded(true);
    tree->setCurrentItem(slc->child(1));
    QMetaObject::invokeMethod(&panel,"onMoveUp");
    app.processEvents();
    assert(last==QStringList({"SLCVH","SLCVV","GRDVV","GRDVH"}));
    tree->setCurrentItem(slc);
    QMetaObject::invokeMethod(&panel,"onMoveDown");
    app.processEvents();
    assert(last==QStringList({"GRDVV","GRDVH","SLCVH","SLCVV"}));
    int changes=0;
    QObject::connect(&panel,&LayerPanel::layerVisibilityChanged,[&](QString,bool){++changes;});
    slc->setCheckState(0,Qt::Unchecked);
    slc->setCheckState(0,Qt::Checked);
    assert(changes==4 && panel.orderedLayerIds()==last);
    auto* moved=slc->takeChild(1);
    slc->insertChild(0,moved);
    app.processEvents();
    assert(last==QStringList({"GRDVV","GRDVH","SLCVV","SLCVH"}));
    panel.onLayerRemoved("GRDVV");
    app.processEvents();
    assert(last==QStringList({"GRDVH","SLCVV","SLCVH"}));
}
