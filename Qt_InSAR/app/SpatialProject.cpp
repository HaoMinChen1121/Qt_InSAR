#include "ui/Radar/NisarDisplay.h"
#include "renderers/ProductPresentation.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Map/SarMapMarks.h"
#include <QTreeWidgetItemIterator>
#include <cmath>
#include "app/ProjectManager/ProjectState.h"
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

void ApplicationController::connectSpatialControls()
{
    LayerPanel* layerPanel = mMainWindow->layerPanel();
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
    for(auto a:mMainWindow->findChildren<QAction*>()){
        const auto id=a->objectName();
        if(id=="actOpen"||id=="actLoadWF")connect(a,&QAction::triggered,this,&ApplicationController::openSpatialProject);
        if(id=="actSave"||id=="actSaveWF")connect(a,&QAction::triggered,this,&ApplicationController::saveSpatialProject);
    }
    mProjectButton=spatial::statusControl(mMainWindow,mMainWindow->projectAction());
    mCanvasButton=spatial::statusControl(mMainWindow,mMainWindow->canvasAction());
    mFollowButton=spatial::statusControl(mMainWindow,mMainWindow->followAction());
    for(auto button:{mProjectButton,mCanvasButton,mFollowButton})
        mMainWindow->statusBar()->addPermanentWidget(button);
    auto crsProject=QgsProject::instance();
    if(crsProject->crs().isValid()&&(!crsProject->fileName().isEmpty()||!crsProject->mapLayers().isEmpty()))
        followProject();
    if(!mViewPolicy.initialized&&crsProject->crs().isValid()&&
       canvas->mapSettings().destinationCrs()!=crsProject->crs())
        canvas->setDestinationCrs(crsProject->crs());
    updateCrsLabel();
    connect(crsProject,&QgsProject::crsChanged,this,[this]{
        if(mWritingProject||mShuttingDown)return;
        mViewPolicy.initialized=true;
        if(mViewPolicy.following&&!applyView(spatial::ViewCommand::Follow,QgsProject::instance()->crs()))
            mViewPolicy.following=false;
        updateCrsLabel();
    });
    connect(mMainWindow->mapCanvasWidget(),&MapCanvasWidget::canvasCrsRequested,this,
        [this](const QgsCoordinateReferenceSystem& c){applyView(spatial::ViewCommand::Canvas,c);});
    connect(layerPanel,&LayerPanel::inspectProductUtm,this,[this,canvas](const QString& owner){
        auto layer=QgsProject::instance()->mapLayer(owner);
        if(!layer)return;
        const auto source=layer->crs();
        const auto view=canvas->mapSettings().destinationCrs();
        const auto limits=view.bounds();
        const auto title=tr("UTM 分带与适用范围");
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(layer->source().toUtf8().constData(),GA_ReadOnly)),GDALClose);
        double gt[6];
        if(!ds||!source.isValid()||ds->GetGeoTransform(gt)!=CE_None){
            QMessageBox::warning(mMainWindow,title,tr("无法读取产品原始仿射格网"));return;
        }
        spatial::UtmFootprint footprint;
        const auto ll=QgsCoordinateReferenceSystem::fromEpsgId(4326);
        int outside=0;
        QString problem;
        // Use the outermost sample centers, including shared HGT endpoints.
        for(int i=0;i<=16;++i)for(int j=0;j<=16;++j){
            if(i&&i<16&&j&&j<16&&!(i==8&&j==8))continue;
            double x,y;
            GDALApplyGeoTransform(gt,.5+(ds->GetRasterXSize()-1)*(i/16.),
                                    .5+(ds->GetRasterYSize()-1)*(j/16.),&x,&y);
            const auto point=spatial::displayPoint(source,ll,QgsPointXY(x,y));
            if(!point.ok()||!point.detail.isEmpty()){
                QMessageBox::warning(mMainWindow,title,tr("无法可靠核验产品范围  ")+point.detail);return;
            }
            if(!limits.isNull()&&!spatial::inside(point.point,limits.xMinimum(),limits.yMinimum(),
                                                   limits.xMaximum(),limits.yMaximum()))++outside;
            if(problem.isEmpty()){
                try{footprint.add(point.point.x,point.point.y);}
                catch(const std::runtime_error& e){problem=QString::fromUtf8(e.what());}
            }
        }
        ds.reset();
        int code=0;
        if(problem.isEmpty()){
            try{code=footprint.select();}
            catch(const std::runtime_error& e){problem=QString::fromUtf8(e.what());}
        }
        QString summary=tr("产品 %1   画布 %2\n格网边缘及中心共 65 个检查点\n")
            .arg(source.authid(),view.authid());
        summary+=limits.isNull()?tr("画布适用范围未知"):tr("超出画布适用范围的检查点  %1").arg(outside);
        if(!problem.isEmpty()){
            QMessageBox::information(mMainWindow,title,summary+"\n"+problem);return;
        }
        auto target=QgsCoordinateReferenceSystem::fromEpsgId(code);
        if(!target.isValid()){QMessageBox::warning(mMainWindow,title,tr("缺少目标 EPSG 定义"));return;}
        summary+=tr("\n推荐 WGS 84 / UTM %1%2 · EPSG:%3\n经度范围 %4° 至 %5°，中央经线 %6°\n仅用于显示预检，是否切换独立画布并缩放到产品？")
            .arg(code%100).arg(code>=32700?"S":"N").arg(code).arg(6*(code%100)-186)
            .arg(6*(code%100)-180).arg(6*(code%100)-183);
        QgsRectangle box;
        try{
            QgsCoordinateTransform transform(source,target,QgsProject::instance()->transformContext());
            box=transform.transformBoundingBox(layer->extent());
            if(!transform.isValid()||transform.fallbackOperationOccurred()||!box.isFinite()||box.isEmpty()){
                QMessageBox::warning(mMainWindow,title,tr("目标范围不可用，保留原视图"));return;
            }
        }catch(const QgsCsException&){QMessageBox::warning(mMainWindow,title,tr("目标范围转换失败"));return;}
        QMessageBox prompt(QMessageBox::Question,title,summary,QMessageBox::Yes|QMessageBox::No,mMainWindow);
        prompt.button(QMessageBox::Yes)->setText(tr("切换并缩放"));
        prompt.button(QMessageBox::No)->setText(tr("保持当前画布"));
        prompt.setDefaultButton(QMessageBox::No);
        if(prompt.exec()==QMessageBox::Yes)applyView(spatial::ViewCommand::ZoomProduct,target,&box);
    });
    connect(layerPanel,&LayerPanel::matchProductCrs,this,[this](const QString& owner,bool fit){
        auto layer=QgsProject::instance()->mapLayer(owner);
        if(!layer)return;
        const auto bounds=layer->extent();
        applyView(fit?spatial::ViewCommand::ZoomProduct:spatial::ViewCommand::MatchProduct,
                  layer->crs(),fit?&bounds:nullptr);
    });
}

namespace {
bool horizontalView(const QgsCoordinateReferenceSystem& c){
    return c.isValid()&&(c.type()==Qgis::CrsType::Geographic2d||c.type()==Qgis::CrsType::Projected);
}
QString viewName(const QgsCoordinateReferenceSystem& c){
    if(!c.isValid())return QStringLiteral("未设置");
    return c.authid().isEmpty()?c.description():c.authid();
}
}
void ApplicationController::updateCrsLabel(){
    auto canvas=mMainWindow->mapCanvasWidget()->mapCanvas();
    const auto project=QgsProject::instance()->crs();
    const auto dest=canvas->mapSettings().destinationCrs();
    mProjectButton->setText(tr("工程 %1 ▾").arg(viewName(project)));
    mCanvasButton->setText(tr("画布 %1 ▾").arg(viewName(dest)));
    mProjectButton->setToolTip(tr("设置工程坐标系\n")+project.description());
    mCanvasButton->setToolTip(tr("独立设置画布坐标系\n")+dest.description());
    mFollowButton->setText(mViewPolicy.following?tr("跟随工程"):tr("独立 · 恢复跟随"));
    mFollowButton->setEnabled(!mViewPolicy.following&&project.isValid());
}
void ApplicationController::setProjectEpsg(int epsg){
    applyView(spatial::ViewCommand::Project,QgsCoordinateReferenceSystem::fromEpsgId(epsg));
}
void ApplicationController::setCanvasEpsg(int epsg){
    applyView(spatial::ViewCommand::Canvas,QgsCoordinateReferenceSystem::fromEpsgId(epsg));
}
void ApplicationController::followProject(){
    applyView(spatial::ViewCommand::Follow,QgsProject::instance()->crs());
}
bool ApplicationController::applyView(spatial::ViewCommand cmd,const QgsCoordinateReferenceSystem& crs,
                                      const QgsRectangle* fit){
    auto project=QgsProject::instance();
    auto canvas=mMainWindow->mapCanvasWidget()->mapCanvas();
    auto plan=mViewPolicy.plan(cmd);
    auto fail=[this](QString why){
        mMainWindow->processingMonitorPanel()->onError(why);
        mMainWindow->statusBar()->showMessage(why,5000);
        return false;
    };
    if(!horizontalView(crs))return fail(tr("请选择有效的二维地理或投影坐标系"));
    if(plan.fit&&(!fit||fit->isEmpty()||!fit->isFinite()))return fail(tr("产品范围无效，已保留原视图"));
    const auto old=canvas->mapSettings().destinationCrs();
    const auto box=canvas->extent();
    const auto scale=canvas->scale();
    const bool switchView=plan.canvas&&old!=crs;
    const bool preserve=switchView&&!plan.fit&&cmd!=spatial::ViewCommand::FirstLayer&&
        old.isValid()&&!box.isEmpty()&&!canvas->layers().isEmpty();
    QgsPointXY center;
    QString warning;
    if(preserve){
        if(!box.isFinite()||!std::isfinite(scale)||scale<=0)return fail(tr("当前视图范围或比例尺无效"));
        auto ll=spatial::displayPoint(old,QgsCoordinateReferenceSystem::fromEpsgId(4326),canvas->center());
        if(!ll.ok())return fail(ll.detail);
        auto dest=spatial::displayPoint(old,crs,canvas->center(),&ll.point);
        if(!dest.ok())return fail(dest.detail);
        center=QgsPointXY(dest.point.x,dest.point.y);
        warning=dest.detail.isEmpty()?ll.detail:dest.detail;
    }
    if(switchView||plan.fit){
        auto restore=[&]{
            if(old.isValid())canvas->setDestinationCrs(old);
            if(box.isFinite()&&!box.isEmpty())canvas->setExtent(box);
            canvas->refresh();
        };
        try{
            if(switchView)canvas->setDestinationCrs(crs);
            if(plan.fit)canvas->setExtent(*fit);
            else if(preserve){canvas->setCenter(center);canvas->zoomScale(scale);}
            if(canvas->mapSettings().destinationCrs()!=crs||
               ((plan.fit||preserve)&&(!canvas->extent().isFinite()||canvas->extent().isEmpty()))){
                restore();return fail(tr("无法建立目标视图，已尝试恢复"));
            }
        }catch(const QgsCsException&){
            restore();return fail(tr("投影切换失败，已尝试恢复"));
        }
        if(switchView)canvas->clearExtentHistory();
        canvas->refresh();
    }
    mViewPolicy.commit(plan);
    if(plan.project&&project->crs()!=crs){
        QScopedValueRollback<bool> changing(mWritingProject,true);
        project->setCrs(crs);
    }
    updateCrsLabel();
    if(!warning.isEmpty()){
        mMainWindow->processingMonitorPanel()->appendLog(warning,"#BB6600");
        mMainWindow->statusBar()->showMessage(warning,6000);
    }
    return true;
}

void ApplicationController::saveSpatialProject(){
    if(mShuttingDown)return;
    auto c=mMainWindow->mapCanvasWidget()->mapCanvas();
    auto project=QgsProject::instance();
    auto path=QFileDialog::getSaveFileName(mMainWindow,tr("保存空间工程"),{},tr("空间工程 (*.insarproj)"));
    if(path.isEmpty())return;
    if(!path.endsWith(".insarproj",Qt::CaseInsensitive)){
        path+=".insarproj";
        if(QFileInfo::exists(path)&&QMessageBox::question(mMainWindow,tr("保存工程"),tr("覆盖已有空间工程？"))!=QMessageBox::Yes)return;
    }
    try{
        spatial::ProjectState s;
        auto encode=[](const QgsCoordinateReferenceSystem& crs){
            return crs.authid().startsWith("EPSG:")?crs.authid():crs.toWkt();
        };
        if(mBackscatter)s.backscatterRefs=mBackscatter->save(QFileInfo(path).absoluteDir());
        s.project=encode(project->crs());
        s.canvas=encode(c->mapSettings().destinationCrs());
        s.following=mViewPolicy.following;
        s.x=c->center().x();s.y=c->center().y();s.scale=c->scale();
        for(auto node:project->layerTreeRoot()->findLayers()){
            auto layer=node->layer();
            if(!layer||layer->customProperty("isTerrainQuality").toBool()||layer->customProperty("backscatterPreview").isValid())continue;
            auto f=layer->customProperty("projectSource",layer->source()).toString();
            if(layer->customProperty("isTerrain").toBool()){
                auto product=mMainWindow->terrainPanel()->products.find(layer->source());
                if(product&&QFileInfo(product->manifest).isFile())f=product->manifest;
            }
            if(QFileInfo(f).isFile()&&!s.files.contains(f))s.files.prepend(QFileInfo(f).absoluteFilePath());
        }
        if(!s.backscatterRefs.isEmpty()&&s.files.isEmpty()&&!mViewPolicy.initialized){s.project.clear();s.canvas.clear();}
        s.sarAnalysis=mSarWindow?mSarWindow->state():mSarState;
        s.save(path);
        mMainWindow->statusBar()->showMessage(tr("空间工程已保存，引用 %1 个文件").arg(s.files.size()+s.backscatterRefs.size()),5000);
    }catch(const std::exception& e){QMessageBox::warning(mMainWindow,tr("保存失败"),QString::fromUtf8(e.what()));}
}
void ApplicationController::openSpatialProject(){
    if(mShuttingDown)return;
    auto path=QFileDialog::getOpenFileName(mMainWindow,tr("打开空间工程"),{},tr("空间工程 (*.insarproj)"));
    if(path.isEmpty())return;
    try{
        auto s=spatial::ProjectState::read(path);
        auto decode=[](const QString& text){
            return text.startsWith("EPSG:")?QgsCoordinateReferenceSystem::fromEpsgId(text.mid(5).toInt()):
                QgsCoordinateReferenceSystem::fromWkt(text);
        };
        auto p=decode(s.project),v=decode(s.canvas);
        bool onlyRadar=!s.backscatterRefs.isEmpty()&&s.project.isEmpty();
        spatial::ProjectState::require(onlyRadar||(horizontalView(p)&&horizontalView(v)));
        if(QMessageBox::question(mMainWindow,tr("恢复空间工程"),
            tr("将恢复工程和画布坐标系，保留现有图层并合并 %1 个文件引用。请仅打开可信工程。继续？").arg(s.files.size()+s.backscatterRefs.size()),
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        if(onlyRadar){
            if(mBackscatter)mBackscatter->restore(QFileInfo(path).absoluteDir(),s.backscatterRefs);
            return;
        }
        if(!applyView(spatial::ViewCommand::Canvas,v)||!applyView(spatial::ViewCommand::Project,p))return;
        if(s.following&&!applyView(spatial::ViewCommand::Follow,p))return;
        if(!s.sarAnalysis.isEmpty()){
            mSarState=s.sarAnalysis;
            if(mSarWindow)mSarWindow->restore(mSarState);
        }
        QSet<QString> loaded;
        for(auto l:QgsProject::instance()->mapLayers())
            loaded.insert(QFileInfo(l->customProperty("projectSource",l->source()).toString()).canonicalFilePath());
        for(auto f:s.files){
            QFileInfo info(f);
            if(!info.isFile()){
                mMainWindow->processingMonitorPanel()->appendLog(tr("工程引用缺失：%1").arg(f),"#BB6600");
                continue;
            }
            if(loaded.contains(info.canonicalFilePath()))continue;
            emit mMainWindow->layerPanel()->layerAddRequested({f});
            loaded.insert(info.canonicalFilePath());
        }
        auto c=mMainWindow->mapCanvasWidget()->mapCanvas();
        if(mBackscatter)mBackscatter->restore(QFileInfo(path).absoluteDir(),s.backscatterRefs);
        c->setCenter(QgsPointXY(s.x,s.y));c->zoomScale(s.scale);c->refresh();
        updateCrsLabel();
    }catch(const std::exception& e){QMessageBox::warning(mMainWindow,tr("打开失败"),QString::fromUtf8(e.what()));}
}
