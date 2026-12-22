#include "ui/LayerPanel.h"
#include "ui/Terrain/TerrainMetadataPanel.h"
#include <QApplication>
#include <QTreeWidget>
#include <QTemporaryDir>
#include <cassert>
#include <iostream>
int main(int argc,char** argv){
    QApplication app(argc,argv);
    LayerPanel layers;
    TerrainMetadataPanel metadata(nullptr);
    QString current;
    QObject::connect(&layers,&LayerPanel::layerSelectionChanged,[&](const QString& id){current=id;});
    layers.onLayerLoaded("sar","IW1","VV","master");
    layers.onLayerLoaded("slave","IW1","VV","slave");
    layers.onLayerLoaded("a","a.tif","DEM");layers.onLayerLoaded("b","b.tif","DSM");
    auto tree=layers.findChild<QTreeWidget*>();assert(tree);
    layers.focusTerrain("a","DEM");assert(current=="a");
    layers.focusTerrain("b","DSM");assert(current=="b");
    tree->setCurrentItem(tree->topLevelItem(2));assert(current=="slave");
    tree->setCurrentItem(tree->topLevelItem(3)->child(0));assert(current=="sar");
    tree->setCurrentItem(tree->topLevelItem(0));assert(current=="b");
    terrain::Metadata m;m.w=30111;m.h=17186;m.crs="UTM 43N";
    TerrainProfile p;p.kind="DSM";p.datum="EGM96";p.grid="grid.tif";
    metadata.display("b","b.tif",m,p);
    auto contains=[&](QString text){for(auto l:metadata.widget()->findChildren<QLabel*>())if(l->text()==text)return true;return false;};
    assert(contains("b.tif") && contains("grid.tif"));
    metadata.display("a","a.tif",m,TerrainProfile{});
    assert(!contains("b.tif") && !contains("grid.tif") && contains("a.tif"));
    QTemporaryDir home;assert(home.isValid());
    QSettings::setPath(QSettings::NativeFormat,QSettings::UserScope,home.path());
    QFile f(home.filePath("test.tif"));assert(f.open(QIODevice::WriteOnly));f.write("123");f.close();
    assert(p.save(f.fileName()));
    TerrainProfile copy;assert(TerrainProfile::load(f.fileName(),copy) && copy.grid==p.grid && copy.kind=="DSM");
    assert(f.open(QIODevice::Append));f.write("456");f.close();assert(!TerrainProfile::load(f.fileName(),copy));
    std::cout<<"selection, metadata and profile invalidation OK"<<std::endl;
}
