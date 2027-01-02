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
#include "io/GeoTIFF/PixelProbe.h"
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

void ApplicationController::connectLayerEvents()
{
    LayerPanel* layerPanel = mMainWindow->layerPanel();
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
    connect(layerPanel, &LayerPanel::layerOrderChanged, this, [this]() {
        if (!mShuttingDown) rebuildCanvasLayers();
    });

    connect(layerPanel, &LayerPanel::layerVisibilityChanged, this,
        [this](const QString& id, bool visible) {
        QgsLayerTreeLayer* node = QgsProject::instance()->layerTreeRoot()->findLayer(id);
        if (node) {
            node->setItemVisibilityChecked(visible);
        } else {
            QgsMapLayer* layer = QgsProject::instance()->mapLayer(id);
            if (layer) {
                QgsProject::instance()->layerTreeRoot()->insertLayer(0, layer);
                qWarning() << "[Layer] 图层在注册表但不在树中, 已恢复:" << layer->name();
            }
        }
        rebuildCanvasLayers();
    });

    connect(layerPanel, &LayerPanel::layerRemoveRequested, this,
        [this, layerPanel](const QStringList& ids) {
        QgsLayerTreeGroup* root = QgsProject::instance()->layerTreeRoot();
        for (const QString& id : ids) {
            QgsLayerTreeLayer* node = root->findLayer(id);
            QgsLayerTreeNode* parent = node ? node->parent() : nullptr;
            auto panel=mMainWindow->terrainPanel();
            if(id==mProbeId){mProbe.reset();mProbeId.clear();}
            panel->forgetLayer(id);
            if(panel->layerId==id){panel->display({},{},{},{});mMainWindow->setActiveTerrain({});}
            QgsProject::instance()->removeMapLayer(id);
            layerPanel->onLayerRemoved(id);  // 同步移除 QTreeWidget 项
            if (parent && parent != root && parent->children().isEmpty()) {
                QgsLayerTreeNode* gp = parent->parent();
                if (gp) static_cast<QgsLayerTreeGroup*>(gp)->removeChildNode(parent);
            }
        }
        rebuildCanvasLayers();
        auto view=mMainWindow->mapCanvasWidget()->mapCanvas();
        if(!QgsProject::instance()->mapLayer(view->property("sampleId").toString())){
            mMainWindow->clearPhaseMetadata();displaySar({});
        }
    });

    connect(layerPanel, &LayerPanel::fullExtentRequested, this,
        [canvas]() {
            canvas->zoomToFullExtent();
        });

    connect(layerPanel, &LayerPanel::zoomToLayerRequested, this,
        [this,canvas](const QString& id) {
        QgsMapLayer* layer = QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        auto target=canvas->mapSettings().destinationCrs();
        if(!layer->crs().isValid() || !target.isValid()){
            mMainWindow->processingMonitorPanel()->onError(QStringLiteral("缺少坐标系，无法缩放至图层"));return;
        }
        try {
            QgsCoordinateTransform tr(layer->crs(),target,QgsProject::instance());
            auto box=tr.transformBoundingBox(layer->extent());
            if(!box.isEmpty() && box.isFinite()){canvas->setExtent(box);canvas->refresh();}
        }catch(const QgsCsException&){mMainWindow->processingMonitorPanel()->onError(QStringLiteral("图层范围转换失败"));}
    });

    connect(layerPanel,&LayerPanel::configureElevation,this,[this](const QString& id){
        auto layer=QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        mMainWindow->editTerrainHeight(layer->source());
    });
    connect(layerPanel,&LayerPanel::exportElevation,this,[this](const QString& id){
        if(auto layer=QgsProject::instance()->mapLayer(id))mMainWindow->exportTerrainHeight(layer->source());
    });
    connect(canvas,&QgsMapCanvas::xyCoordinates,this,[this,canvas](const QgsPointXY& p){
        if(mShuttingDown)return;
        auto mapCrs=canvas->mapSettings().destinationCrs();
        QString msg=mapCrs.authid()+"  "+p.toString(5);
        auto lyr=qobject_cast<QgsRasterLayer*>(QgsProject::instance()->mapLayer(canvas->property("sampleId").toString()));
        auto ll=spatial::displayPoint(mapCrs,QgsCoordinateReferenceSystem("EPSG:4326"),p);
        if(!ll.detail.isEmpty())msg+="  "+ll.detail;
        if(ll.ok()){
            msg+=tr("   经度 / 纬度 ")+QgsPointXY(ll.point.x,ll.point.y).toString(6);
            if(lyr&&lyr->isValid()&&!lyr->extent().isEmpty()){
                auto local=spatial::displayPoint(mapCrs,lyr->crs(),p,&ll.point);
                if(!local.detail.isEmpty()&&local.detail!=ll.detail)msg+="  "+local.detail;
                if(!local.ok()){mMainWindow->statusBar()->showMessage(msg,1200);return;}
                const QgsPointXY q(local.point.x,local.point.y);
                const QString source=lyr->source();
                if(mProbeId!=lyr->id()||mProbeSource!=source){
                    mProbe.reset();mProbeId=lyr->id();mProbeSource=source;
                    if(lyr->providerType()=="gdal"&&QFileInfo(source).isFile()){
                        auto candidate=std::make_unique<spatial::PixelProbe>();
                        if(candidate->open(source))mProbe=std::move(candidate);
                    }
                }
                bool numeric=false;
                if(mProbe){
                    const auto pixel=mProbe->read(q.x(),q.y());
                    if(pixel.state!=spatial::SampleState::Outside){
                        numeric=pixel.state==spatial::SampleState::Valid;
                        const QString value=numeric?QString::number(pixel.value,'g',10):
                            (pixel.state==spatial::SampleState::Missing?tr("NoData"):tr("读取失败"));
                        msg+=tr("   行 %1  列 %2   波段1 %3   %4")
                             .arg(pixel.row+1).arg(pixel.col+1).arg(value,lyr->name());
                    }
                }else if(lyr->extent().contains(q)&&lyr->dataProvider()){
                    // A provider may expose a warped or GCP preview without a native affine grid.
                    bool ok=false;
                    const auto val=lyr->dataProvider()->sample(q,1,&ok);
                    numeric=ok&&std::isfinite(val);
                    msg+=tr("   显示采样 %1 · 原始行列不可用   %2")
                         .arg(numeric?QString::number(val,'g',10):QStringLiteral("NoData"),lyr->name());
                }
                if(numeric&&((source.contains("_los_")&&source.endsWith("_mm.tif"))||QFileInfo(source).fileName()=="los_mm.tif"))msg+=" mm";
            }
        }
        mMainWindow->statusBar()->showMessage(msg,1200);
    });
    connect(layerPanel,&LayerPanel::layerSelectionChanged,this,[this,canvas](const QString& id){
        if(id!=mProbeId){mProbe.reset();mProbeId.clear();}
        canvas->setProperty("sampleId",id);
        mMainWindow->clearPhaseMetadata();
        if(id.isEmpty()){displaySar({});return;}
        if(auto current=QgsProject::instance()->mapLayer(id)){
            auto path=current->customProperty("geoManifest").toString();
            if(!path.isEmpty()){
                auto root=stage::read(path);
                auto report=stage::read(QFileInfo(path).dir().filePath("geocoded_quality.json"));
                mMainWindow->showOutputGrid(path,report.isEmpty()?root:report);
            }
        }
        auto layer=QgsProject::instance()->mapLayer(id);
        if(!layer)return;
        const QString owner=layer->customProperty("terrainOwner").toString();
        const QString selectedBand=owner.isEmpty()?QString():layer->name();
        if(!owner.isEmpty()){
            layer=QgsProject::instance()->mapLayer(owner);
            if(!layer)return;
        }
        if(layer->customProperty("isTerrain").toBool()){
            const auto mainId=layer->id();
            auto path=layer->source();
            TerrainProfile profile;terrain::Raster input;
            if(!terrain::ProfileStore::load(path,profile))profile.kind=layer->customProperty("terrainKind","DEM").toString();
            if(input.open(path)){
                const auto info=terrain::TerrainReaderFactory::identify(path,input.m);
                const auto caption=terrain::TerrainReaderFactory::shortName(path,info,profile.userProduct);
                mMainWindow->setActiveTerrain(path,caption);
                auto panel=mMainWindow->layerPanel();
                if(panel->canAttachTerrain(mainId)){
                    terrain::TerrainProductNode product;
                    product.id=mainId;product.path=path;product.caption=caption;product.kind=profile.kind;
                    product.discover(info,input.m);
                    QVariantMap qualityPaths;
                    for(auto& band:product.bands){
                        auto aux=new QgsRasterLayer(band.uri,band.label,"gdal",QgsRasterLayer::LayerOptions(false));
                        if(!aux->isValid()){delete aux;product.issues<<band.path;continue;}
                        if(band.cache)QObject::connect(aux,&QObject::destroyed,[keep=band.cache](){Q_UNUSED(keep);});
                        aux->setCustomProperty("terrainOwner",mainId);
                        aux->setCustomProperty("terrainAsset",band.path);
                        band.id=aux->id();
                        qualityPaths.insert(band.label,band.path);
                        auto project=QgsProject::instance();
                        project->addMapLayer(aux,false);
                        auto node=project->layerTreeRoot()->insertLayer(0,aux);
                        node->setItemVisibilityChecked(false);
                    }
                    layer->setCustomProperty("terrainQualityPaths",qualityPaths);
                    layer->setCustomProperty("terrainIssues",product.issues.join("\n"));
                    panel->attachTerrainProduct(product);
                }
                panel->setTerrainCaption(mainId,caption,path);
                QMap<QString,QString> bands;
                const auto paths=layer->customProperty("terrainQualityPaths").toMap();
                for(auto it=paths.cbegin();it!=paths.cend();++it)bands.insert(it.key(),it.value().toString());
                mMainWindow->terrainPanel()->display(mainId,path,input.m,profile,&info,selectedBand,layer->customProperty("terrainIssues").toString(),bands);
            }else{
                mMainWindow->setActiveTerrain({});
                mMainWindow->terrainPanel()->display({},{},{},{});
            }
            mMainWindow->showTerrainTab(true);
            return;
        }
        if(mMainWindow->showPhaseMetadata(layer->customProperty("phaseReportSource").toString(),layer->customProperty("projectSource").toString()))return;
        displaySar(layer->customProperty("sarSource").toString(),layer->customProperty("phaseReportSource").toString());
    });
}

void ApplicationController::rebuildCanvasLayers()
{
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
    if (!canvas) return;

    QgsLayerTree* root = QgsProject::instance()->layerTreeRoot();
    QList<QgsMapLayer*> visible;
    // QgsMapCanvas draws the first layer on top. Preserve the panel order
    // across product groups, individual bands and visibility changes.
    QStringList ids = mMainWindow->layerPanel()->orderedLayerIds();
    for (const QString& id : root->findLayerIds())
        if (!ids.contains(id)) ids.append(id);  // Unmanaged project layers
    for (const QString& id : ids) {
        QgsLayerTreeLayer* node = root->findLayer(id);
        if (node && node->isVisible()) {
            QgsMapLayer* layer = node->layer();
            if (layer) visible.append(layer);
        }
    }
    QStringList order;
    for(auto layer:visible)if(!layer->customProperty("sarSource").toString().isEmpty())
        order<<layer->customProperty("phaseReportSource").toString();
    if(auto panel=mMainWindow->sarMetadataPanel())panel->setCanvasOrder(order);
    canvas->setLayers(visible);
    canvas->refresh();

    // 自动选择已在 onSarProductOpenRequested 中处理，此处不再重复

    if (mMainWindow->masterButton() && !mProductRegistry.isEmpty())
        mMainWindow->masterButton()->setMenu(buildProductMenu(true));
    if (mMainWindow->slaveButton() && !mProductRegistry.isEmpty())
        mMainWindow->slaveButton()->setMenu(buildProductMenu(false));
}
