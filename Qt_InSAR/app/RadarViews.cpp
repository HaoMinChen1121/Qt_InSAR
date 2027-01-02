#include "io/Terrain/TerrainProfileStore.h"
#include "ui/Radar/NisarDisplay.h"
#include "renderers/ProductPresentation.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Map/SarMapMarks.h"
#include <QTreeWidgetItemIterator>
#include <cmath>
#include <QAction>
#include "domain/spatial/UtmFootprint.h"
#include <QAbstractButton>
#include "domain/spatial/PixelGrid.h"
#include <qgssinglebandpseudocolorrenderer.h>
#include <qgsrastershader.h>
#include <qgscolorrampshader.h>
#include "ui/Dialogs/Terrain/TerrainMetadataPanel.h"
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include "domain/spatial/CanvasTransform.h"
#include "app/ApplicationController.h"
#include "ui/Map/BackscatterWorkspace.h"
#include "products/Stage.h"
#include "ui/Radar/RadarPreview.h"
#include <QStatusBar>
#include <QLabel>
#include <QScopedValueRollback>
#include <qgscoordinatetransform.h>
#include <qgsrasterdataprovider.h>
#include <qgspalettedrasterrenderer.h>
#include "ui/mainwindow.h"
#include "ui/Map/SpatialControls.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Progress/ProcessingMonitorPanel.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Metadata/SarMetadataPanel.h"
#include "renderers/RasterRenderer.h"
#include <gdal_priv.h>
#include <qgsrasterlayer.h>
#include <qgslayertree.h>
#include <qgslayertreegroup.h>
#include <qgsproject.h>
#include <qgsmapcanvas.h>
#include <qgsrectangle.h>
#include <qgscoordinatereferencesystem.h>
#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QFileDialog>
#include <QDebug>
#include <QMessageBox>
#include <QMenu>
#include <QToolButton>
#include <QApplication>
#include <algorithm>

void ApplicationController::connectRadarViews()
{
    LayerPanel* layerPanel = mMainWindow->layerPanel();
    auto tabs=qobject_cast<QTabWidget*>(mMainWindow->centralWidget());
    if(tabs){
        auto dock=new QDockWidget(tr("后向散射与质量"),mMainWindow);
        dock->setObjectName("BackscatterMetadata");dock->setMinimumWidth(360);
        mMainWindow->addDockWidget(Qt::RightDockWidgetArea,dock);
        if(auto sar=mMainWindow->findChild<QDockWidget*>("SarMetadataDock"))mMainWindow->tabifyDockWidget(sar,dock);
        dock->hide();
        mBackscatter=new backscatter::Workspace(layerPanel,tabs,dock);
        mBackscatter->terrainForPlan=[this](grdrd::Request& req){
            req.dem=mMainWindow->processingTerrainPath();
            req.profile=mMainWindow->processingTerrainProfile();
        };
        mBackscatter->showMap=[this,layerPanel,tabs](QString file,QString title){
            auto project=QgsProject::instance();
            auto focus=[&](QgsMapLayer* l){
                tabs->setCurrentIndex(0);
                if(auto node=project->layerTreeRoot()->findLayer(l->id()))node->setItemVisibilityChecked(true);
                rebuildCanvasLayers();
                emit layerPanel->zoomToLayerRequested(l->id());
            };
            for(auto l:project->mapLayers())if(l->customProperty("backscatterPreview").toString()==file){focus(l);return;}
            auto l=new QgsRasterLayer(file,title,"gdal");
            if(!l->isValid()||!l->crs().isValid()){delete l;QMessageBox::warning(mMainWindow,tr("地图预览"),tr("预览图层定位失败"));return;}
            l->setCustomProperty("backscatterPreview",file);
            project->addMapLayer(l);
            layerPanel->onLayerLoaded(l->id(),title,tr("预览"));
            if(!mViewPolicy.initialized)applyView(spatial::ViewCommand::FirstLayer,l->crs());
            mMainWindow->processingMonitorPanel()->appendLog(tr("定位点近似预览，未地形校正，不用于精确测量。"),"#BB6600");
            focus(l);
        };
    }
    connect(layerPanel,&LayerPanel::radarSelected,this,[this,tabs](QString p){
        if(!tabs||mShuttingDown)return;
        radarPreview::open(tabs,{p},[this](QString path){mMainWindow->showPhaseMetadata(path);});
    });
    connect(layerPanel,&LayerPanel::radarActivated,this,[tabs](){if(tabs&&tabs->count()>1&&tabs->widget(1)->objectName()!="backscatterPage")tabs->setCurrentIndex(1);});
    connect(layerPanel,&LayerPanel::radarRemoved,this,[this,tabs](){mMainWindow->clearPhaseMetadata();if(tabs)radarPreview::clear(tabs);});
    mMainWindow->terrainPanel()->applyElevation=[](const QString& id,const terrain::ElevationRamp& style){
        auto layer=qobject_cast<QgsRasterLayer*>(QgsProject::instance()->mapLayer(id));
        if(!layer||!layer->isValid()||!layer->customProperty("isTerrain").toBool()
            ||layer->customProperty("isTerrainQuality").toBool()||style.colors.size()<2||!(style.a<style.b))return false;
        auto ramp=new QgsColorRampShader(style.a,style.b);
        ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
        ramp->setClip(false);
        QList<QgsColorRampShader::ColorRampItem> stops;
        for(int i=0;i<style.colors.size();++i){
            const double z=style.a+(style.b-style.a)*(double(i)/(style.colors.size()-1));
            stops.append(QgsColorRampShader::ColorRampItem(z,style.colors[i],QString::number(z,'g',8)));
        }
        ramp->setColorRampItemList(stops);
        auto shader=new QgsRasterShader(style.a,style.b);
        shader->setRasterShaderFunction(ramp);
        auto renderer=new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader);
        if(layer->renderer())renderer->setOpacity(layer->renderer()->opacity());
        layer->setRenderer(renderer);
        layer->triggerRepaint();
        return true;
    };
    connect(layerPanel,&LayerPanel::layerSelectionChanged,this,[tabs](QString){if(tabs)tabs->setCurrentIndex(0);});
    connect(layerPanel,&LayerPanel::layerVisibilityChanged,this,[tabs](QString,bool on){if(tabs&&on)tabs->setCurrentIndex(0);});
    if(auto action=mMainWindow->findChild<QAction*>("actSarCompare"))
        connect(action,&QAction::triggered,this,[this](){
            if(mSarWindow){mSarWindow->show();mSarWindow->raise();mSarWindow->activateWindow();return;}
            QStringList paths;
            for(auto layer:QgsProject::instance()->mapLayers()){
                if(!qobject_cast<QgsRasterLayer*>(layer)||layer->customProperty("rdPol").toString().isEmpty())continue;
                const auto path=layer->customProperty("phaseReportSource").toString();
                const QFileInfo info(path);
                const auto ext=info.suffix().toLower();
                if((ext=="tif"||ext=="tiff")&&info.isFile())paths<<info.absoluteFilePath();
            }
            paths.removeDuplicates();
            paths.sort(Qt::CaseInsensitive);
            auto workbench=new sar74::Workbench(mMainWindow,paths);
            workbench->setAttribute(Qt::WA_DeleteOnClose);
            mSarWindow=workbench;
            workbench->restore(mSarState);
            auto overlay=new sar74::MapMarks(mMainWindow->mapCanvasWidget()->mapCanvas(),workbench);
            workbench->onChange([workbench,overlay]{overlay->refresh();});
            connect(workbench,&QDialog::finished,this,[this,workbench](int){mSarState=workbench->state();mSarWindow=nullptr;});
            workbench->show();
        });
}

void ApplicationController::displaySar(const QString& path,QString raster,bool reload){
    mSarPanelPath=path;
    auto it=mProductRegistry.constFind(path);
    mMainWindow->showTerrainTab(false);
    auto panel=mMainWindow->sarMetadataPanel();
    if(it==mProductRegistry.constEnd()){panel->clearMetadata();return;}
    panel->display(it->snapshot(),raster,mOrbitSummaries.value(path),reload);
}

void ApplicationController::loadTerrain(const QString& path){
    if(terrain::TerrainProductNode::quality(path))return;
    TerrainProfile profile;
    if(!terrain::ProfileStore::load(path,profile))return;
    mMainWindow->setActiveTerrain(path);
    bool found=false;
    for(auto layer:QgsProject::instance()->mapLayers()){
        auto raster=qobject_cast<QgsRasterLayer*>(layer);
        if(!raster || QFileInfo(raster->source())!=QFileInfo(path))continue;
        raster->setCustomProperty("isTerrain",true);
        raster->setCustomProperty("terrainKind",profile.kind);
        found=true;
        mMainWindow->layerPanel()->focusTerrain(layer->id(),profile.kind);
    }
    if(!found)emit mMainWindow->layerPanel()->layerAddRequested({path});

}
