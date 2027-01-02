#include "io/Terrain/TerrainProfileStore.h"
#include "products/ProductDirectory.h"
#include "sensors/NISAR/NisarFiltered.h"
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
#include "io/SarProductFactory.h"
#include "renderers/RasterRenderer.h"
#include "renderers/Sentinel1RasterProvider.h"
#include "renderers/InSarTiffRasterProvider.h"
#include "sensors/Sentinel1/SentinelZipProduct.h"
#include "io/GeoTIFF/GdalSlcReader.h"
#include "io/QSAR/QsarIO.h"
#include "io/ISarProduct.h"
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

namespace {
void applyRdStyle(QgsRasterLayer* layer,bool linear){
    auto pol=layer->customProperty("rdPol").toString();
    if(pol.isEmpty())return;
    bool cross=pol=="VH"||pol=="HV";
    double low=cross?-32:-25,high=cross?-5:0;
    double lo=std::pow(10.,low/10),hi=std::pow(10.,high/10);
    auto ramp=new QgsColorRampShader(lo,hi);
    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
    ramp->setClip(false);
    QList<QgsColorRampShader::ColorRampItem> stops;
    for(int i=0;i<256;++i){
        double t=i/255.,db=low+t*(high-low);
        double v=linear?lo+t*(hi-lo):std::pow(10.,db/10);
        stops.append(QgsColorRampShader::ColorRampItem(v,QColor(i,i,i),linear?QString::number(v):QString::number(db,'f',2)+" dB"));
    }
    ramp->setColorRampItemList(stops);
    auto shader=new QgsRasterShader(lo,hi);
    shader->setRasterShaderFunction(ramp);
    auto renderer=new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader);
    if(layer->renderer())renderer->setOpacity(layer->renderer()->opacity());
    layer->setRenderer(renderer);
    layer->triggerRepaint();
}

// "/vsizip/F:/data/x.zip/...SAFE/measurement/iw1-vv.tiff" → sentinel1zip URI
QString toSentinel1Uri(const QString& path)
{
    QString real = path;
    if (real.startsWith("/vsizip/", Qt::CaseInsensitive))
        real = real.mid(8);
    else if (real.startsWith("/vsizip", Qt::CaseInsensitive))
        real = real.mid(7);
    else
        return QString();
    int zipPos = real.indexOf(".zip/", 0, Qt::CaseInsensitive);
    if (zipPos < 0) return QString();
    QString zipPath = real.left(zipPos + 4);
    QString entry = real.mid(zipPos + 5);
    return Sentinel1RasterProvider::buildUri(zipPath, entry);
}

// 本项目输出的复数 GeoTIFF (单波段 CFloat32) → insartiff URI
QString toInSarTiffUri(const QString& path)
{
    GDALDatasetH hDS = GDALOpenEx(path.toUtf8().constData(),
        GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr, nullptr);
    if (!hDS) return QString();
    bool ours = (GDALGetRasterCount(hDS) == 1)
        && (GDALGetRasterDataType(GDALGetRasterBand(hDS, 1)) == GDT_CFloat32);
    GDALClose(hDS);
    return ours ? InSarTiffRasterProvider::buildUri(path) : QString();
}
} // namespace

void ApplicationController::connectLayerImport()
{
    LayerPanel* layerPanel = mMainWindow->layerPanel();
    QgsMapCanvas* canvas = mMainWindow->mapCanvasWidget()->mapCanvas();
    ProcessingMonitorPanel* monitor = mMainWindow->processingMonitorPanel();
    if(auto action=mMainWindow->findChild<QAction*>("actRdLinear"))
        connect(action,&QAction::toggled,this,[canvas](bool on){
            for(auto map:QgsProject::instance()->mapLayers())
                if(auto raster=qobject_cast<QgsRasterLayer*>(map))applyRdStyle(raster,on);
            canvas->refresh();
        });
    connect(layerPanel, &LayerPanel::layerAddRequested, this,
        [this, canvas, layerPanel, monitor](const QStringList& files) {
        if (mShuttingDown) return;
        QString groupName = mPendingGroupName;

        QHash<QString,QString> geoReports,manifests;
        QHash<QString,platform7::SarProduct> products;
        QHash<QString,bandStyle::Report> reports;
        // 展开 .qsar 产品文件
        QStringList expandedFiles;QSet<QString> hidden647;QHash<QString,QString> fileGroups;
        const auto originalGroup=groupName;
        for (const QString& f : files) {
            if (f.endsWith(".qsar", Qt::CaseInsensitive)) {
                auto root=stage::read(f);
                if(root["productType"].toString().startsWith("ALOS1_")&&root["radar"].toBool()){
                    QStringList paths;
                    for(auto band:root["bands"].toArray()){
                        auto name=band.toObject()["file"].toString();
                        QFileInfo item(QFileInfo(f).dir(),name);
                        if(name!=item.fileName()||!item.isFile()||item.isSymLink()){paths.clear();break;}
                        paths.append(item.absoluteFilePath());
                    }
                    if(paths.isEmpty())QMessageBox::warning(mMainWindow,"ALOS-1","波段缺失，请保留完整成果目录");
                    else layerPanel->registerRadar(f,paths,true);
                    continue;
                }
                if(root["productType"].toString()=="Terrain" ||
                   (root.isEmpty() && QFileInfo(f).fileName().compare("terrain.qsar",Qt::CaseInsensitive)==0)){
                    const auto path=mMainWindow->terrainPanel()->products.restore(mMainWindow,f);
                    if(path.isEmpty())continue;
                    mMainWindow->terrainPanel()->pendingStyles.insert(QFileInfo(path).canonicalFilePath());
                    bool found=false;
                    for(auto layer:QgsProject::instance()->mapLayers()){
                        auto raster=qobject_cast<QgsRasterLayer*>(layer);
                        if(!raster || QFileInfo(raster->source())!=QFileInfo(path))continue;
                        TerrainProfile settings;
                        if(!terrain::ProfileStore::load(path,settings))continue;
                        raster->setCustomProperty("isTerrain",true);
                        raster->setCustomProperty("terrainKind",settings.kind);
                        layerPanel->focusTerrain(layer->id(),settings.kind);
                        found=true;
                        break;
                    }
                    if(!found && !expandedFiles.contains(path)){
                        manifests.insert(path,f);
                        expandedFiles.append(path);
                        fileGroups.insert(path,QString());
                    }
                    continue;
                }
                if(root["productType"]=="GRDBackscatter"){if(mBackscatter)mBackscatter->open(f);continue;}
                QsarProduct qsar = QsarIO::read(f);
                if(root["radar"].toBool()){
                    QStringList paths;
                    for(const auto& b:qsar.bands)if(b.layerType!="complex")paths<<b.file;
                    layerPanel->registerRadar(f,paths,true);
                    continue;
                }
                if(auto tabs=qobject_cast<QTabWidget*>(mMainWindow->centralWidget()))tabs->setCurrentIndex(0);
                if(qsar.productType=="Interferogram"){
                    QStringList radar;
                    for(const auto& b:qsar.bands)if(!b.ifgFile.isEmpty()){
                        auto dir=QFileInfo(b.file).dir();
                        for(auto suffix:QStringList{"phase","filtered_phase","coh","corr","validity"}){
                            auto path=dir.filePath("S1_"+b.polarization+"_"+suffix+".tif");
                            if(QFileInfo(path).isFile())radar<<path;
                        }
                    }
                    layerPanel->registerRadar(f,radar,false);
                }
                bool maps=qsar.productType=="NISAR_GUNW"||qsar.productType=="GRDTerrainCorrected"||qsar.productType=="ASFDiagnostics"||qsar.productType=="LOSDisplacement"||qsar.productType=="Interferogram"||qsar.productType=="UnwrappedPhase"||qsar.productType=="GeocodedPhase";
                if (!qsar.bands.isEmpty()) {
                    const auto product = platform7::describeProduct(f,root,productdir::origin(f));
                    products.insert(f,product);
                    if(product.type=="LOSDisplacement"||product.type=="GeocodedPhase")
                        reports.insert(f,bandStyle::readReport(f,product.report));
                    // 设置分组名
                    if(qsar.productType=="GRDTerrainCorrected"){
                        const auto base=rdDisplay::shortGroup(root,f);
                        mPendingGroupName=base;
                        for(int n=2;QgsProject::instance()->layerTreeRoot()->findGroup(mPendingGroupName);++n)
                            mPendingGroupName=base+" ("+QString::number(n)+")";
                    }else mPendingGroupName = (qsar.productType=="ASFDiagnostics"?tr("ASF 差异诊断"):qsar.productType=="LOSDisplacement"?tr("LOS 相对位移"):qsar.productType=="Interferogram"?tr("干涉图"):qsar.productType=="GeocodedPhase"?tr("地理编码"):qsar.productType=="UnwrappedPhase"?tr("解缠"):qsar.productType=="RegisteredSLC"?tr("配准"):qsar.productType)
                        +" · "+(maps?QFileInfo(f).dir().dirName():qsar.sourceMaster);
                    if(qsar.productType=="GeocodedPhase"){
                        auto report=product.report.isEmpty()
                            ? stage::read(QFileInfo(f).dir().filePath("geocoded_quality.json"))
                            : reports.value(f).data;
                        auto method=report["method"].toString(root["method"].toString());
                        auto label=method.startsWith("component")?tr("同域双线性"):method=="nearest"?tr("最近邻"):tr("方法未知");
                        mPendingGroupName=tr("地理编码 · ")+label+" · "+QFileInfo(f).dir().dirName();
                    }
                    if(qsar.productType=="NISAR_GUNW"){
                        const QString base=nisarView::group(root)+" · "+productdir::caption(QFileInfo(f).dir());
                        mPendingGroupName=base;
                        for(int n=2;QgsProject::instance()->layerTreeRoot()->findGroup(mPendingGroupName);++n)
                            mPendingGroupName=base+" ("+QString::number(n)+")";
                    }
                    groupName = mPendingGroupName;
                    QgsProject::instance()->layerTreeRoot()->insertGroup(0, groupName);
                    // 检查是否有任何 band 标记为 visible (向后兼容旧 .qsar)
                    bool hasVisible = false;
                    for (const auto& b : qsar.bands)
                        if (b.defaultVisible) { hasVisible = true; break; }
                    auto ordered=qsar.bands;
                    if(qsar.productType=="GRDTerrainCorrected")
                        std::stable_sort(ordered.begin(),ordered.end(),[](const auto &a,const auto &b){
                            return rdDisplay::rank(a.layerType)<rdDisplay::rank(b.layerType);
                        });
                    for (const auto& b : ordered) {
                        if(maps&&(!b.ifgFile.isEmpty()||b.layerType=="complex"))continue;
                        if(qsar.productType=="GeocodedPhase" || qsar.productType=="UnwrappedPhase"){
                            if(!QFileInfo(b.file).fileName().contains("_unw_phase"))hidden647.insert(b.file);
                        }else if(hasVisible&&!b.defaultVisible){
                            if(!maps)continue;
                            hidden647.insert(b.file);
                        }
                        fileGroups.insert(b.file,groupName);
                        manifests.insert(b.file,f);
                        if(qsar.productType=="GeocodedPhase")geoReports.insert(b.file,f);
                        expandedFiles.append(b.file);
                    }
                    monitor->appendLog(
                        QStringLiteral("加载QSAR产品: %1 (%2波段)")
                            .arg(QFileInfo(f).fileName()).arg(qsar.bands.size()),
                        "#4CAF50");
                }
            } else {
                expandedFiles.append(f);
            }
        }

        const bool firstLoad=QgsProject::instance()->mapLayers().isEmpty();
        QList<QgsMapLayer*> newLayers;
        QString firstSar;bool firstSarVV=false,assignedSample=false;
        for (const QString& path : expandedFiles) {
            groupName=fileGroups.value(path,originalGroup);
            QFileInfo fi(path);
            QString name = fi.fileName();
            if (name.isEmpty() || path.startsWith("/vsi"))
                name = path.section('/', -1);

            // /vsizip/ 路径 → 自定义 sentinel1zip Provider (ZIP 内直接渲染)
            // 本项目输出 GeoTIFF → insartiff Provider (幅度渲染+快速采样统计)
            // 转换失败则保持原路径交给 GDAL
            QString uri = path;
            QString providerKey;
            TerrainProfile profile;
            const auto stem=fi.completeBaseName().toLower();
            const auto manifest=manifests.value(path);
            const auto display=products.contains(manifest)
                ? bandStyle::forBand(products.value(manifest),path,reports.value(manifest))
                : name.startsWith("ALOS1_") && name.endsWith("_unwrapped_rad.tif")
                    ? bandStyle::presentation(path) : bandStyle::Presentation{};
            const auto &nisarBand=display.band.nativeFields;
            const bool nisar=display.product.sensor=="NISAR";
            auto rd=rdDisplay::read(path,manifests.value(path));
            const bool configured=QFileInfo(path).isFile() && terrain::ProfileStore::load(path,profile);
            const bool isTerrain=QFileInfo(path).isFile() && !terrain::TerrainProductNode::quality(path) && (configured
                || stem.endsWith("_dem") || stem.endsWith("_dsm") || stem.endsWith("_dtm"));
            if(!configured && stem.endsWith("_dsm"))profile.kind="DSM";
            if(!configured && stem.endsWith("_dtm"))profile.kind="DTM";

            if (path.startsWith("/vsi", Qt::CaseInsensitive)) {
                QString converted = toSentinel1Uri(path);
                if (!converted.isEmpty()) {
                    uri = converted;
                    providerKey = QStringLiteral("sentinel1zip");
                }
            } else {
                QString converted = (nisar||isTerrain||!rd.isEmpty()||stem.startsWith("rd_rgb_")||stem.contains("_los_"))?QString():toInSarTiffUri(path);
                if (!converted.isEmpty()) {
                    uri = converted;
                    providerKey = QStringLiteral("insartiff");
                }
            }

            const bool refMask=display.band.role=="reference"||stem.endsWith("_los_reference");
            QgsRasterLayer* layer = refMask
                ? new QgsRasterLayer(uri,name,"gdal",QgsRasterLayer::LayerOptions(false))
                : providerKey.isEmpty()
                ? new QgsRasterLayer(uri, name)
                : new QgsRasterLayer(uri, name, providerKey);
            if (layer->isValid()) {
                if(rd.value("radiometricFlattening").toBool())
                    layer->setCustomProperty("rtcAlgorithm",rdDisplay::algorithm(rd));
                layer->setCustomProperty("phaseReportSource",path);
                layer->setCustomProperty("projectSource",manifests.value(path,path));
                layer->setCustomProperty("geoManifest",geoReports.value(path));
                layer->setCustomProperty("insar_band_path", uri);
                if(mPendingProductRegistry.contains(path))
                    layer->setCustomProperty("sarSource",mPendingProductRegistry.value(path));
                if (!groupName.isEmpty()) {
                    // SAR 产品: 加到项目+分组
                    QgsProject::instance()->addMapLayer(layer, false);
                    QgsLayerTreeGroup* grp = QgsProject::instance()
                        ->layerTreeRoot()->findGroup(groupName);
                    if (grp) grp->addLayer(layer);  // Match LayerPanel::addChild order.
                    else QgsProject::instance()->layerTreeRoot()->insertLayer(0, layer);
                } else {
                    // 通用栅格: QGIS 自动管理图层树
                    QgsProject::instance()->addMapLayer(layer);
                }
                if(!assignedSample&&!hidden647.contains(path)){canvas->setProperty("sampleId",layer->id());assignedSample=true;}
                newLayers.append(layer);
                if(nisar) layer->setName(nisarView::displayTitle(display));
                if(isTerrain){
                    // Keep the native QGIS raster style independent of elevation metadata.
                    layer->setCustomProperty("isTerrain",true);
                    layer->setCustomProperty("terrainKind",profile.kind);
                }
                else if(rd.value("rtcAux").toBool()&&rdDisplay::rank(rd.value("layerType").toString())<2){
                    const auto type=rd.value("layerType").toString();
                    const auto keys=rdDisplay::legend(type);
                    if(type=="rtcMask"){
                        QgsPalettedRasterRenderer::ClassData palette;
                        for(const auto &key:keys)
                            palette.append(QgsPalettedRasterRenderer::Class(key.value,key.color,key.label));
                        layer->setRenderer(new QgsPalettedRasterRenderer(layer->dataProvider(),1,palette));
                    }else{
                        auto ramp=new QgsColorRampShader(0,180);
                        ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
                        using Stop=QgsColorRampShader::ColorRampItem;
                        QList<Stop> stops;
                        for(const auto &key:keys)stops.append(Stop(key.value,key.color,key.label));
                        ramp->setColorRampItemList(stops);
                        auto shader=new QgsRasterShader(0,180);
                        shader->setRasterShaderFunction(ramp);
                        layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                    }
                }
                else if(!rd.isEmpty()&&!rd["rtcAux"].toBool()){
                    layer->setCustomProperty("rdPol",rd["polarization"].toString());
                    auto action=mMainWindow->findChild<QAction*>("actRdLinear");
                    applyRdStyle(layer,action&&action->isChecked());
                }
                else if(stem=="differencelevel"&&fi.dir().exists("asfdiagnostic.qsar")){
                    auto ramp=new QgsColorRampShader(1,7);
                    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Exact);
                    using Stop=QgsColorRampShader::ColorRampItem;
                    ramp->setColorRampItemList({Stop(1,QColor("#13764e")),Stop(2,QColor("#70ba65")),Stop(3,QColor("#efd349")),Stop(4,QColor("#ef882c")),Stop(5,QColor("#d43136")),Stop(6,QColor("#9033b5")),Stop(7,QColor("#45086d"))});
                    auto shader=new QgsRasterShader(1,7);
                    shader->setRasterShaderFunction(ramp);
                    layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                }
                else if(RasterRenderer::applyProductRenderer(layer,display)){
                    // The selected product supplied its own stretch or class palette.
                }
                else if((display.band.role!="los"||display.style==bandStyle::Style::Los)&&
                        (stem.contains("_los_")||fi.dir().exists("asfdiagnostic.qsar"))&&stem.endsWith("_mm")){
                    double L=display.product.report.isEmpty()
                        ? stage::read(fi.dir().filePath("displacement_quality.json"))["limitMm"].toDouble(10)
                        : display.report["limitMm"].toDouble(10);
                    if(fi.dir().exists("asfdiagnostic.qsar"))L=stem=="difference_mm"?stage::read(fi.dir().filePath("asfdiagnostic_quality.json"))["thresholdMm"].toDouble(2):35;
                    auto ramp=new QgsColorRampShader(-L,L);
                    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
                    using Stop=QgsColorRampShader::ColorRampItem;
                    ramp->setColorRampItemList({Stop(-L,QColor("#2166ac")),Stop(0,Qt::white),Stop(L,QColor("#b2182b"))});
                    auto shader=new QgsRasterShader(-L,L);
                    shader->setRasterShaderFunction(ramp);
                    layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(),1,shader));
                }
                else if(!refMask) RasterRenderer::applyAutoRenderer(layer, name);
                QString layerType = (rd.isEmpty()||rd["rtcAux"].toBool())?QStringLiteral("Raster"):QStringLiteral("RD");
                if (name.contains("_phase")) layerType = QStringLiteral("相位");
                else if (name.contains("_coh") || name.contains("_corr")) layerType = QStringLiteral("相干性");
                if(isTerrain)layerType=profile.kind;
                if(name.contains("_conncomp"))layerType=tr("连通域");
                else if(name.contains("_interp_reason"))layerType=tr("插值分类");
                else if(name.contains("_interp_delta"))layerType=tr("插值差值");
                else if(name.contains("_reason"))layerType=tr("排除原因");
                else if(name.contains("_mask")||name.contains("_validity"))layerType=tr("掩膜");
                else if(name.contains("_reliability"))layerType=tr("可靠等级");
                if(display.style==bandStyle::Style::Wrapped||display.style==bandStyle::Style::Unwrapped)layerType=tr("相位");
                if(display.style==bandStyle::Style::Coherence)layerType=tr("相干性");
                if(display.style==bandStyle::Style::Components)layerType=tr("连通域");
                if(display.style==bandStyle::Style::Los||(!display.known()&&stem.endsWith("_los_disp_mm")))layerType=tr("LOS 位移 (mm)");
                if(display.band.role=="mask")layerType=tr("掩膜");
                if(display.band.role=="reason")layerType=tr("排除原因");
                if(display.band.role=="reliability")layerType=tr("可靠等级");
                if(stem.endsWith("_los_minus_asf_mm"))layerType=tr("本地 − ASF (mm)");
                if(stem.endsWith("_los_reference"))layerType=tr("参考像元");
                if(stem.endsWith("_los_cycle_candidates"))layerType=tr("疑似整周跳变");
                if(stem.endsWith("_los_atmosphere_corrected_mm"))layerType=tr("大气改正 LOS (mm)");
                auto classes=radarPreview::legend(name);
                if(!display.known()&&(refMask||(!groupName.isEmpty()&&name.startsWith("S1_")))&&!classes.isEmpty()&&
                   !name.contains("_conncomp")&&!name.contains("_components")&&!isTerrain){
                    QgsPalettedRasterRenderer::ClassData palette;
                    for(auto item:classes.split("  ",Qt::SkipEmptyParts)){
                        int code=item.left(1).toInt();
                        palette.append(QgsPalettedRasterRenderer::Class(code,radarPreview::color(code),item));
                    }
                    layer->setRenderer(new QgsPalettedRasterRenderer(layer->dataProvider(),1,palette));
                }
                const auto owner=layer->customProperty("sarSource").toString();
                const auto src=mProductRegistry.constFind(owner);
                const auto sar=src==mProductRegistry.constEnd()?SarProductModel{}:src->snapshot();
                const auto descriptor=sar.find(path);
                bool visible=!hidden647.contains(path);
                if(descriptor&&sar.sentinel()&&firstSarVV)
                    visible=descriptor->polarization=="VV";
                if(!visible)if(auto node=QgsProject::instance()->layerTreeRoot()->findLayer(layer->id()))
                    node->setItemVisibilityChecked(false);
                QString displayName=name;
                if(nisar){displayName=nisarView::displayTitle(display);layerType=nisarBand["unit"].toString();}
                if(!rd.isEmpty())displayName=rdDisplay::shortBand(rd);
 if(fi.dir().exists("asfdiagnostic.qsar")){
 QMap<QString,QString> titles={{"difference_mm","本地 − ASF (mm)"},{"pairedlocal_mm","共同基准本地 (mm)"},{"pairedasf_mm","共同基准 ASF (mm)"},{"patchid","异常斑块编号"},{"differencelevel","绝对差等级"},{"candidatecycle","疑似整周异常"}};
 displayName=titles.value(stem,name);layerType=stem.startsWith("paired")?"配对":stem.endsWith("_mm")?"差值":stem=="differencelevel"?"分级":"异常";}
                if(descriptor){
                    layerPanel->addSarBand(layer->id(),sar,path,visible);
                    if(firstSar.isEmpty()){firstSar=layer->id();firstSarVV=descriptor->polarization=="VV";}
                }else layerPanel->onLayerLoaded(layer->id(), displayName,
                    layerType, groupName,visible);
                if(!rd.isEmpty()){
                    if(auto tree=layerPanel->findChild<QTreeWidget*>()){
                        for(QTreeWidgetItemIterator it(tree);*it;++it){
                            if((*it)->data(0,Qt::UserRole).toString()!=layer->id())continue;
                            (*it)->setToolTip(1,rdDisplay::title(rd.value("layerType").toString())+"\n"+path);
                            if(auto parent=(*it)->parent()){
                                if(manifests.contains(path))parent->setToolTip(1,groupName+"\n"+manifests.value(path));
                            }
                            break;
                        }
                    }
                }
                if(isTerrain)layerPanel->focusTerrain(layer->id(),profile.kind);
                qDebug() << "[InSAR] Layer loaded:" << name;
            } else {
                layerPanel->onLayerError(QStringLiteral("无法加载: %1").arg(name));
                delete layer;
            }
        }

        bool initial=false;
        if(!mViewPolicy.initialized){
            for(auto layer:newLayers){
                if(!layer->crs().isValid())continue;
                if(applyView(spatial::ViewCommand::FirstLayer,layer->crs())){
                    initial=true;break;
                }
            }
        }
        rebuildCanvasLayers();
        QSet<QString> reported;
        const auto dest=canvas->mapSettings().destinationCrs();
        const auto bounds=dest.bounds();
        for(auto layer:newLayers){
            const auto path=layer->customProperty("phaseReportSource").toString();
            const auto product=geoReports.value(path);
            if(!product.isEmpty()){
                if(reported.contains(product))continue;
                reported.insert(product);
                mMainWindow->showOutputGrid(product,stage::read(QFileInfo(product).dir().filePath("geocoded_quality.json")));
            }
            if((product.isEmpty()&&!layer->customProperty("isTerrain").toBool())||
               !dest.isValid()||bounds.isNull()||!layer->crs().isValid()||layer->crs()==dest)continue;
            const auto ll=spatial::displayPoint(layer->crs(),QgsCoordinateReferenceSystem::fromEpsgId(4326),layer->extent().center());
            if(!ll.ok()||!spatial::inside(ll.point,bounds.xMinimum(),bounds.yMinimum(),bounds.xMaximum(),bounds.yMaximum()))
                monitor->appendLog(tr("%1（%2）%3。画布 %4 保持不变，建议通过状态栏选择产品坐标系。")
                    .arg(layer->name(),layer->crs().authid(),ll.ok()?tr("中心超出画布投影适用范围，显示可能变形"):tr("中心坐标无法核验"),dest.authid()),"#BB6600");
        }
        updateCrsLabel();
        if(initial || (!newLayers.isEmpty() && (firstLoad||canvas->extent().isEmpty())))canvas->zoomToFullExtent();
        for(auto layer:newLayers){
            auto path=layer->customProperty("phaseReportSource").toString();
            if(!hidden647.contains(path)&&mMainWindow->showPhaseMetadata(path,layer->customProperty("projectSource").toString())){
                layerPanel->activateMap(layer->id());
 if(QFileInfo(path).dir().exists("asfdiagnostic.qsar")&&mMainWindow->openAsf)mMainWindow->openAsf(QFileInfo(path).absolutePath());
 break;
            }
        }
        if(!firstSar.isEmpty())layerPanel->activateMap(firstSar);
        mPendingGroupName.clear();
        if (mPendingLoadCount > 0) --mPendingLoadCount;
    });
}
