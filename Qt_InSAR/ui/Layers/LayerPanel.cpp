#include "products/ProductDirectory.h"
#include "ui/Radar/NisarDisplay.h"
#include "products/Stage.h"
#include "ui/Ribbon/IconManager.h"
#include <QMessageBox>
#include <QStyle>
#include <QShortcut>
#include <QSignalBlocker>
#include <QFileInfo>
#include <QDir>
#include "ui/Layers/LayerPanel.h"
#include "services/grd/BackscatterProduct.h"
#include "io/SarProductModel.h"
#include "ui/Dialogs/Terrain/TerrainProductNode.h"
namespace {constexpr int TerrainOwner=Qt::UserRole+95;}
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QTimer>
#include <QToolBar>
#include <QAction>
#include <QSlider>
#include <QLabel>
#include <QFileDialog>
#include <QMenu>
#include <QHeaderView>
#include <QFont>
#include <QColor>

namespace {
constexpr int SarOwner=Qt::UserRole+103;
QList<QTreeWidgetItem*> leaves(QTreeWidgetItem* node){
    QList<QTreeWidgetItem*> result;
    if(!node->childCount())result<<node;
    else for(int i=0;i<node->childCount();++i)result.append(leaves(node->child(i)));
    return result;
}
bool enabledPath(QTreeWidgetItem* item){
    for(;item;item=item->parent())if(item->checkState(0)!=Qt::Checked)return false;
    return true;
}
QTreeWidgetItem* preferred(QTreeWidgetItem* node){
    const auto items=leaves(node);
    for(auto i:items)if(enabledPath(i))return i;
    return items.first();
}
}
void LayerPanel::addSarBand(const QString& id,const SarProductModel& model,const QString& path,bool visible){
    auto b=model.find(path);
    if(!b||orderedLayerIds().contains(id))return;
    QSignalBlocker block(mTree);
    auto make=[&](QTreeWidgetItem* parent,QString label,QString tip,QString uid){
        auto node=new QTreeWidgetItem;
        node->setText(1,label);node->setToolTip(1,tip);
        node->setData(0,Qt::UserRole,uid);node->setData(0,SarOwner,model.source);
        node->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable|Qt::ItemIsUserCheckable);
        node->setCheckState(0,Qt::Checked);
        if(parent)parent->addChild(node);else mTree->insertTopLevelItem(0,node);
        node->setExpanded(true);
        return node;
    };
    QTreeWidgetItem* root=nullptr;
    for(int i=0;i<mTree->topLevelItemCount();++i)
        if(mTree->topLevelItem(i)->data(0,SarOwner).toString()==model.source)root=mTree->topLevelItem(i);
    if(!root){
        auto shortName=model.caption().section(" · ",0,1);
        if(model.sentinel()&&model.sensor.acquisitionMode=="IW")shortName.replace(" IW "," · ");
        root=make(nullptr,shortName,model.caption()+"\n"+model.source,"__group__");
        root->setIcon(1,IconManager::icon("map/stack-2"));
        root->setBackground(1,QColor("#e4eef6"));
        auto f=root->font(1);f.setBold(true);root->setFont(1,f);
    }
    auto parent=root;
    QString label=b->polarization+" · "+b->subSwath;
    if(model.type()=="SLC"&&!b->polarization.isEmpty()){
        for(int i=0;i<root->childCount();++i)
            if(root->child(i)->text(1)==b->polarization)parent=root->child(i);
        if(parent==root)parent=make(root,b->polarization,model.source,"__group__");
        label=b->subSwath;
    }else if(model.type()=="GRD"&&model.sentinel())label=b->polarization+" · DN";
    if(parent!=root&&(!parent->childCount()||visible))parent->setCheckState(0,visible?Qt::Checked:Qt::Unchecked);
    auto leaf=make(parent,label,b->polarization+" / "+b->subSwath+"\n"+path,id);
    leaf->setCheckState(0,visible?Qt::Checked:Qt::Unchecked);
    leaf->setText(2,b->burstCount>0?QString("%1 Burst").arg(b->burstCount):b->dataType);
}
namespace {constexpr int BackPath=Qt::UserRole+135,BackIndex=BackPath+1;}
void LayerPanel::addBackscatter(const backscatter::Product& p,int index){
    QSignalBlocker block(mTree);
    for(int i=0;i<mTree->topLevelItemCount();++i)
        if(mTree->topLevelItem(i)->data(0,BackPath)==p.manifest){delete mTree->takeTopLevelItem(i);break;}
    auto root=new QTreeWidgetItem;
    root->setText(1,p.caption);root->setToolTip(1,p.manifest);
    root->setIcon(1,IconManager::icon("map/stack-2"));
    root->setData(0,BackPath,p.manifest);root->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable);
    root->setBackground(1,QColor("#dceef6"));mTree->insertTopLevelItem(0,root);
    QMap<QString,QTreeWidgetItem*> nodes;
    QTreeWidgetItem* focus=nullptr;
    for(int k=0;k<p.bands.size();++k){
        const auto& b=p.bands[k];
        auto& pol=nodes[b.pol];
        if(!pol){
            pol=new QTreeWidgetItem(root);pol->setText(1,b.pol);pol->setData(0,BackPath,p.manifest);
            pol->setFlags(root->flags());pol->setExpanded(true);
        }
        auto leaf=new QTreeWidgetItem(pol);
        leaf->setText(1,b.caption);leaf->setToolTip(1,b.path);
        leaf->setData(0,BackPath,p.manifest);leaf->setData(0,BackIndex,k);leaf->setFlags(root->flags());
        if(index==k)focus=leaf;
    }
    root->setExpanded(true);mTree->setCurrentItem(focus?focus:root);
    block.unblock();onItemSelectionChanged();
}
LayerPanel::LayerPanel(QWidget* parent) : QWidget(parent) { setupUI(); }

void LayerPanel::setupUI()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // ── 工具栏 ──
    mToolbar = new QToolBar(this);
    mToolbar->setIconSize(QSize(24, 24));
    mToolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    mToolbar->setMovable(false);
    mToolbar->setStyleSheet(
        QStringLiteral("QToolBar { spacing: 4px; padding: 2px; }"
                       "QToolButton { padding: 4px; }"));

    mToolbar->addAction(IconManager::icon("project/file-import", QIcon(":/icon/icon/save.svg")),
                        QStringLiteral("添加图层"), this, &LayerPanel::onAddLayer);
    mToolbar->addAction(QIcon(":/icon/icon/delete.svg"),
                        QStringLiteral("移除图层"), this, &LayerPanel::onRemoveLayer);
    mToolbar->addSeparator();
    mToolbar->addAction(QIcon(":/icon/icon/undo.svg"),
                        QStringLiteral("上移"), this, &LayerPanel::onMoveUp);
    mToolbar->addAction(QIcon(":/icon/icon/redo.svg"),
                        QStringLiteral("下移"), this, &LayerPanel::onMoveDown);
    mToolbar->addSeparator();
    mToolbar->addAction(IconManager::icon("map/zoom-in", QIcon(":/icon/icon/layout.svg")),
                        QStringLiteral("缩放到图层"), this, &LayerPanel::onZoomToLayer);
    mToolbar->addAction(IconManager::icon("map/maximize", QIcon(":/icon/icon/wordwrap.svg")),
                        QStringLiteral("全图"), this, [this]() {
        emit fullExtentRequested();
    });
    layout->addWidget(mToolbar);

    // ── 图层树 ──
    mTree = new QTreeWidget(this);
    mTree->setHeaderLabels({QStringLiteral(""), QStringLiteral("图层名称"), QStringLiteral("类型")});
    mTree->setColumnCount(3);
    mTree->header()->setStretchLastSection(false);
    mTree->header()->setSectionResizeMode(0, QHeaderView::Fixed);
    mTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    mTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    // QTreeView reserves two indentation levels before a child indicator.
    const int indent=qMax(16,mTree->fontMetrics().height());
    mTree->setIndentation(indent);
    int check=mTree->style()->pixelMetric(QStyle::PM_IndicatorWidth,nullptr,mTree);
    mTree->setColumnWidth(0,3*indent+qMax(check,20)+14);
    mTree->setStyleSheet("QTreeWidget::item { padding: 4px 3px; }");
    mTree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    mTree->setHeaderHidden(true);
    mTree->setSelectionMode(QAbstractItemView::SingleSelection);
    mTree->setDragDropMode(QAbstractItemView::InternalMove);
    mTree->setContextMenuPolicy(Qt::CustomContextMenu);
    mTree->setAlternatingRowColors(true);
    mTree->setRootIsDecorated(true);

    mTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    mTree->setTextElideMode(Qt::ElideMiddle);
    layout->addWidget(mTree);

    // ── 透明度控制 ──
    auto* opacityLayout = new QHBoxLayout();
    auto* opacityTitle = new QLabel(QStringLiteral("透明度:"), this);
    mOpacityLabel = new QLabel("100%", this);
    mOpacityLabel->setFixedWidth(40);
    mOpacityLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    mOpacitySlider = new QSlider(Qt::Horizontal, this);
    mOpacitySlider->setRange(0, 100);
    mOpacitySlider->setValue(100);
    mOpacitySlider->setTickPosition(QSlider::NoTicks);
    opacityLayout->addWidget(opacityTitle);
    opacityLayout->addWidget(mOpacitySlider);
    opacityLayout->addWidget(mOpacityLabel);
    layout->addLayout(opacityLayout);

    connect(mOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        mOpacityLabel->setText(QStringLiteral("%1%").arg(val));
        QList<QTreeWidgetItem*> sel = mTree->selectedItems();
        if (!sel.isEmpty()) {
            auto item=mTree->currentItem();
        if(!item || !item->isSelected())item=sel.first();
        if(item->data(0,SarOwner).isValid())item=preferred(item);
        else if(item->childCount()&&!item->data(0,TerrainOwner).isValid())item=item->child(0);
        QString id=item->data(0,Qt::UserRole).toString();
            if(id=="__group__")id=item->data(0,TerrainOwner).toString();
            if (!id.isEmpty() && id != "__group__")
                emit opacityChanged(id, val / 100.0);
        }
    });

    // Qt internal drops may emit remove + insert instead of rowsMoved.
    // Coalesce changes and read the tree only when the move is complete.
    auto* orderTimer = new QTimer(this);
    orderTimer->setSingleShot(true);
    auto scheduleOrder = [orderTimer]() { orderTimer->start(0); };
    connect(mTree->model(), &QAbstractItemModel::rowsRemoved, this, scheduleOrder);
    connect(mTree->model(), &QAbstractItemModel::rowsMoved, this, scheduleOrder);
    connect(orderTimer, &QTimer::timeout, this, [this]() {
        emit layerOrderChanged(orderedLayerIds());
    });
    connect(mTree,&QTreeWidget::itemClicked,this,[this](QTreeWidgetItem* item,int){
        if(item->data(0,BackPath).isValid())emit backscatterFocus();
        if(item->data(0,Qt::UserRole+48).isValid())emit radarActivated();
    });
    connect(new QShortcut(QKeySequence(Qt::Key_F7),this),&QShortcut::activated,this,[this]{compareMaps();});
    connect(new QShortcut(QKeySequence(Qt::Key_F8),this),&QShortcut::activated,this,[this]{compareMaps(true);});
    connect(mTree, &QTreeWidget::itemChanged, this, &LayerPanel::onItemChanged);
    connect(mTree, &QTreeWidget::itemSelectionChanged, this, &LayerPanel::onItemSelectionChanged);
    connect(mTree, &QTreeWidget::customContextMenuRequested, this, &LayerPanel::onContextMenu);
}

QStringList LayerPanel::orderedLayerIds() const
{
    QStringList ids;
    // Preorder includes collapsed groups. QGIS handles visibility separately.
    for (QTreeWidgetItemIterator it(mTree); *it; ++it) {
        const QString id = (*it)->data(0, Qt::UserRole).toString();
        if (!id.isEmpty() && id != "__group__") ids.append(id);
    }
    return ids;
}

// ── 添加图层 ──
void LayerPanel::onAddLayer()
{
    QStringList files = QFileDialog::getOpenFileNames(this,
        QStringLiteral("选择图层文件"), QString(),
        QStringLiteral("所有支持格式 (*.zip *.SAFE *.tif *.tiff *.img);;"
                       "Sentinel-1 (*.zip *.SAFE);;"
                       "通用栅格 (*.tif *.tiff *.img);;"
                       "所有文件 (*.*)"));
    if (!files.isEmpty())
        emit layerAddRequested(files);
}

// ── 移除图层（多选支持） ──
namespace { constexpr int RadarRole=Qt::UserRole+48; }
void LayerPanel::registerRadar(QString product,QStringList paths,bool activate){
    paths.removeDuplicates();
    if(paths.isEmpty())return;
    for(int i=0;i<mTree->topLevelItemCount();++i){
        auto top=mTree->topLevelItem(i);
        if(top->data(0,RadarRole).toString()==product){delete top;break;}
    }
    auto group=new QTreeWidgetItem;
    auto productName=QFileInfo(product).fileName();
    group->setIcon(1, IconManager::icon(productName=="burst.qsar" ? "sar/radar" :
        productName=="filtered.qsar" ? "process/filter" :
        productName=="unwrapped.qsar" ? "process/timeline" : "process/ripple"));
    group->setText(1,(productName=="burst.qsar"?tr("Burst 提取"):productName=="filtered.qsar"?tr("滤波"):productName=="unwrapped.qsar"?tr("解缠"):tr("干涉图"))+" · "+productdir::caption(QFileInfo(product).dir()));group->setText(2,tr("雷达"));
    auto manifest=stage::read(product);
    const bool nisar=manifest["nisar"].isObject()||manifest["productType"].toString().startsWith("NISAR_");
    if(manifest["alos"].isObject()){
        auto title=manifest["alos"].toObject()["title"].toString();
        if(QFileInfo(product).dir().exists("processing.json"))title+=" · "+productdir::caption(QFileInfo(product).dir());
        group->setText(1,title);
    }
    if(nisar)group->setText(1,nisarView::group(manifest)+" · "+productdir::caption(QFileInfo(product).dir()));
    group->setToolTip(1,product);group->setData(0,RadarRole,product);
    group->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable);
    group->setBackground(1,QColor("#d9efed"));
    mTree->insertTopLevelItem(0,group);
    if(productName=="burst.qsar"){
        auto dir=QFileInfo(product).dir();
        QMap<QString,QTreeWidgetItem*> nodes;
        for(QString stem:QStringList{"subset","joint"})
            if(dir.exists(stem+"_amplitude.vrt")){
                paths.prepend(dir.filePath(stem+"_validity.vrt"));
                paths.prepend(dir.filePath(stem+"_amplitude.vrt"));
            }
        for(auto path:paths){
            QString stem=QFileInfo(path).completeBaseName().section('_',0,-2);
            if(!nodes.contains(stem)){
                auto node=new QTreeWidgetItem(group);
                node->setText(1,stem=="subset"?tr("连续子集"):stem=="joint"?tr("联合预览 · 非连续或时序未核实"):stem.section('_',-3).replace("_"," "));
                node->setData(0,RadarRole,path);node->setToolTip(1,stem);
                nodes.insert(stem,node);
            }
            auto item=new QTreeWidgetItem(nodes[stem]);
            if (!path.contains("_validity.")) item->setIcon(1, IconManager::icon("sar/wave-sine"));
            item->setText(1,path.contains("_validity.")?tr("有效掩膜"):tr("幅度 / 复数"));
            item->setData(0,RadarRole,path);item->setToolTip(1,path);
        }
        group->setExpanded(activate);group->child(0)->setExpanded(activate);
        if(activate)mTree->setCurrentItem(group->child(0)->child(0));
        return;
    }
    for(auto path:paths){
        auto item=new QTreeWidgetItem(group);
        auto n=QFileInfo(path).fileName();
        item->setText(1,n);item->setToolTip(1,path);
        item->setText(2,n.contains("conncomp")||n.contains("components")?tr("连通域"):
            n.contains("reliability")?tr("可靠性"):n.contains("reason")?tr("原因"):
            n.contains("mask")||n.contains("validity")?tr("掩膜"):
            n.contains("_coh")?tr("相干性"):n.contains("_corr")?tr("集中度"):tr("相位"));
        item->setData(0,RadarRole,path);item->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable);
    }
    for(int i=0;i<group->childCount();++i){
        auto b=group->child(i);
        if(productName=="burst.qsar"){auto file=QFileInfo(b->toolTip(1)).completeBaseName();b->setText(1,file.section('_',-4,-2).replace("_"," "));b->setText(2,file.endsWith("_amplitude")?tr("幅度"):tr("掩膜"));continue;}
        if(manifest["alos"].isObject()){
            auto data=manifest["bands"].toArray().at(i).toObject();
            b->setText(1,data["label"].toString());b->setText(2,data["unit"].toString());continue;
        }
        if(nisar){
            auto data=nisarView::band(manifest,b->toolTip(1));
            b->setText(1,nisarView::title(data));b->setText(2,data["unit"].toString());
            continue;
        }
        b->setText(1,b->text(1).section('_',1,1)+" "+(b->text(1).contains("filtered")?tr("滤波"):QString())+b->text(2));
    }
    group->setExpanded(activate);
    if(activate)mTree->setCurrentItem(group->child(0));
}
void LayerPanel::onRemoveLayer()
{
    QList<QTreeWidgetItem*> selected = mTree->selectedItems();
    if (selected.isEmpty()) return;

    if(selected.first()->data(0,BackPath).isValid()){
        auto r=selected.first();while(r->parent())r=r->parent();
        auto path=r->data(0,BackPath).toString();
        {QSignalBlocker block(mTree);delete r;}
        emit backscatterRemoved(path);return;
    }
    auto owner=selected.first()->data(0,TerrainOwner).toString();
    if(!owner.isEmpty()){
        auto group=selected.first();
        if(group->parent())group=group->parent();
        QStringList ids;
        for(int i=0;i<group->childCount();++i){
            auto id=group->child(i)->data(0,Qt::UserRole).toString();
            if(!id.isEmpty()&&id!=owner)ids<<id;
        }
        ids<<owner;
        emit layerRemoveRequested(ids);return;
    }
    if(selected.first()->data(0,RadarRole).isValid()){
        auto item=selected.first();
        while(item->parent())item=item->parent();
        delete item;
        emit radarRemoved();return;
    }
    QStringList ids;
    for (auto* item : selected) {
        QString id = item->data(0, Qt::UserRole).toString();
        if (id == "__group__") {
            if(item->data(0,SarOwner).isValid()){
                for(auto leaf:leaves(item))ids<<leaf->data(0,Qt::UserRole).toString();
                continue;
            }
            // 移除整个产品分组
            for (int i = 0; i < item->childCount(); ++i)
                ids << item->child(i)->data(0, Qt::UserRole).toString();
        } else if (!id.isEmpty()) {
            ids << id;
        }
    }
    if (!ids.isEmpty())
        emit layerRemoveRequested(ids);
}

// ── 缩放到图层 ──
void LayerPanel::onZoomToLayer()
{
    QList<QTreeWidgetItem*> sel = mTree->selectedItems();
    if (sel.isEmpty()) return;
    QString id = sel.first()->data(0, Qt::UserRole).toString();
    if(sel.first()->data(0,SarOwner).isValid())id=preferred(sel.first())->data(0,Qt::UserRole).toString();
    if(id=="__group__"||id.isEmpty())id=sel.first()->data(0,TerrainOwner).toString();
    if (!id.isEmpty() && id != "__group__")
        emit zoomToLayerRequested(id);
}

// ── 上移/下移 ──
void LayerPanel::onMoveUp()
{
    QList<QTreeWidgetItem*> sel = mTree->selectedItems();
    if (sel.isEmpty()||sel.first()->data(0,BackPath).isValid()) return;
    QTreeWidgetItem* item = sel.first();
    if(item->parent()&&item->data(0,TerrainOwner).isValid())item=item->parent();
    QTreeWidgetItem* parent = item->parent();
    int idx = parent ? parent->indexOfChild(item) : mTree->indexOfTopLevelItem(item);
    if (idx <= 0) return;
    QTreeWidgetItem* taken = parent ? parent->takeChild(idx) : mTree->takeTopLevelItem(idx);
    if (parent) parent->insertChild(idx - 1, taken);
    else mTree->insertTopLevelItem(idx - 1, taken);
    mTree->setCurrentItem(taken);
}

void LayerPanel::onMoveDown()
{
    QList<QTreeWidgetItem*> sel = mTree->selectedItems();
    if (sel.isEmpty()||sel.first()->data(0,BackPath).isValid()) return;
    QTreeWidgetItem* item = sel.first();
    if(item->parent()&&item->data(0,TerrainOwner).isValid())item=item->parent();
    QTreeWidgetItem* parent = item->parent();
    int count = parent ? parent->childCount() : mTree->topLevelItemCount();
    int idx = parent ? parent->indexOfChild(item) : mTree->indexOfTopLevelItem(item);
    if (idx < 0 || idx >= count - 1) return;
    QTreeWidgetItem* taken = parent ? parent->takeChild(idx) : mTree->takeTopLevelItem(idx);
    if (parent) parent->insertChild(idx + 1, taken);
    else mTree->insertTopLevelItem(idx + 1, taken);
    mTree->setCurrentItem(taken);
}

// ── 复选框变化 ──
static QTreeWidgetItem* checkedBand(QTreeWidgetItem* item){
    if(item->checkState(0)!=Qt::Checked)return nullptr;
    if(!item->childCount())return item;
    for(int i=0;i<item->childCount();++i)
        if(auto child=checkedBand(item->child(i)))return child;
    return nullptr;
}

void LayerPanel::onItemChanged(QTreeWidgetItem* item, int column)
{
    if (column != 0) return;
    QString id = item->data(0, Qt::UserRole).toString();
    if(id.isEmpty())return;
    const bool on=item->checkState(0)==Qt::Checked;
    auto parent=item->parent();
    if(item->data(0,SarOwner).isValid()){
        auto root=item;
        {
            QSignalBlocker guard(mTree);
            while(root->parent()){
                root=root->parent();
                if(on)root->setCheckState(0,Qt::Checked);
            }
            if(on&&item->childCount()){
                bool any=false;
                for(auto leaf:leaves(item))any|=enabledPath(leaf);
                if(!any)for(auto leaf:leaves(item))
                    for(auto p=leaf;p!=item;p=p->parent())p->setCheckState(0,Qt::Checked);
            }
        }
        for(auto leaf:leaves(root))emit layerVisibilityChanged(leaf->data(0,Qt::UserRole).toString(),enabledPath(leaf));
        auto target=item->childCount()?preferred(on?item:root):item;
        {QSignalBlocker guard(mTree);mTree->setCurrentItem(target);}
        onItemSelectionChanged();return;
    }
    if(id=="__group__"){
        if(item->data(0,TerrainOwner).isValid()){
            QSignalBlocker guard(mTree);
            item->setText(2,on?QString():tr("已隐藏"));
            if(on && !checkedBand(item)){
                const auto owner=item->data(0,TerrainOwner).toString();
                for(int i=0;i<item->childCount();++i)
                    if(item->child(i)->data(0,Qt::UserRole).toString()==owner)
                        item->child(i)->setCheckState(0,Qt::Checked);
            }
        }
        // Parent is a display gate. Child checks remain the user's saved selection.
        for(int i=0;i<item->childCount();++i){
            auto child=item->child(i);
            if(!child->data(0,Qt::UserRole).toString().isEmpty())emit layerVisibilityChanged(child->data(0,Qt::UserRole).toString(),on&&child->checkState(0)==Qt::Checked);
        }
    }else{
        if(on&&parent&&parent->checkState(0)!=Qt::Checked){
            parent->setCheckState(0,Qt::Checked);
        }else {
            emit layerVisibilityChanged(id,on);
            if(!on && parent && parent->data(0,TerrainOwner).isValid() &&
               parent->checkState(0)==Qt::Checked && !checkedBand(parent)){
                parent->setCheckState(0,Qt::Unchecked);
                return;
            }
        }
    }
    auto target=on?item:nullptr;
    if(!target&&parent&&parent->checkState(0)==Qt::Checked)target=checkedBand(parent);
    for(int i=0;!target&&i<mTree->topLevelItemCount();++i)
        target=checkedBand(mTree->topLevelItem(i));
    if(target){
        {QSignalBlocker block(mTree);mTree->setCurrentItem(target);}
        onItemSelectionChanged();
    }else{
        mTree->clearSelection();
        emit layerSelectionChanged({});
    }
}

void LayerPanel::activateMap(const QString& id){
    for(QTreeWidgetItemIterator it(mTree);*it;++it)
        if((*it)->data(0,Qt::UserRole).toString()==id){mTree->setCurrentItem(*it);return;}
}

void LayerPanel::soloBand(QTreeWidgetItem* band){
    auto group=band?band->parent():nullptr;
    if(!group||group->data(0,Qt::UserRole)!="__group__")return;
    if(band->data(0,SarOwner).isValid()){
        while(group->parent())group=group->parent();
        {
            QSignalBlocker guard(mTree);
            group->setCheckState(0,Qt::Checked);
            for(auto leaf:leaves(group)){
                bool show=leaf==band||leaf->parent()==band;
                leaf->setCheckState(0,show?Qt::Checked:Qt::Unchecked);
                if(leaf->parent()!=group)leaf->parent()->setCheckState(0,
                    (leaf->parent()==band||leaf->parent()==band->parent())?Qt::Checked:Qt::Unchecked);
            }
        }
        onItemChanged(group,0);return;
    }
    {
        QSignalBlocker block(mTree);
        group->setCheckState(0,Qt::Checked);
        for(int i=0;i<group->childCount();++i)
            if(!group->child(i)->data(0,Qt::UserRole).toString().isEmpty())group->child(i)->setCheckState(0,group->child(i)==band?Qt::Checked:Qt::Unchecked);
    }
    onItemChanged(group,0);
    mTree->setCurrentItem(band);
}

void LayerPanel::compareMaps(bool restore){
    QList<QTreeWidgetItem*> groups;
    auto current=mTree->currentItem();
    if(current&&current->parent())current=current->parent();
    constexpr int saved=Qt::UserRole+80;
    for(int i=0;i<mTree->topLevelItemCount();++i){
        auto g=mTree->topLevelItem(i);
        if(g->data(0,Qt::UserRole)=="__group__"&&g->text(1).startsWith(tr("地理编码")))groups<<g;
    }
    if(!restore&&groups.size()<2)return;
    int next=(groups.indexOf(current)+1)%qMax(1,groups.size());
    for(auto g:groups){
        auto prev=g->data(0,saved);
        if(restore&&!prev.isValid())continue;
        {
            QSignalBlocker block(mTree);
            if(restore)g->setData(0,saved,QVariant());
            else if(!prev.isValid())g->setData(0,saved,int(g->checkState(0)));
        }
        g->setCheckState(0,restore?Qt::CheckState(prev.toInt()):(g==groups[next]?Qt::Checked:Qt::Unchecked));
    }
    if(!restore)mTree->setCurrentItem(groups[next]);
}

void LayerPanel::onItemSelectionChanged()
{
    QList<QTreeWidgetItem*> sel = mTree->selectedItems();
    if (!sel.isEmpty()) {
        auto item=mTree->currentItem();
        if(!item || !item->isSelected())item=sel.first();
        if(item->data(0,BackPath).isValid()){
            while(item->childCount())item=item->child(0);
            emit backscatterSelected(item->data(0,BackPath).toString(),item->data(0,BackIndex).toInt());return;
        }
        if(item->data(0,TerrainOwner).isValid()&&(item->childCount()||item->data(0,Qt::UserRole).toString().isEmpty())){
            emit layerSelectionChanged(item->data(0,TerrainOwner).toString());return;
        }
        if(item->childCount()){
            if(item->data(0,SarOwner).isValid())item=preferred(item);
            else if(item->data(0,RadarRole).isValid()){while(item->childCount())item=item->child(0);}
            else if(auto band=checkedBand(item))item=band;
            else {emit layerSelectionChanged({});return;}
        }
        if(item->data(0,RadarRole).isValid()){
            emit radarSelected(item->data(0,RadarRole).toString());return;
        }
        QString id=item->data(0,Qt::UserRole).toString();
        if (!id.isEmpty() && id != "__group__")
            emit layerSelectionChanged(id);
    }
}

// ── 右键菜单 ──
void LayerPanel::onContextMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = mTree->itemAt(pos);
    if (!item) return;
    QString id = item->data(0, Qt::UserRole).toString();

    QMenu menu(this);
    if(item->data(0,BackPath).isValid()){
        mTree->setCurrentItem(item);
        auto quick=menu.addAction(tr("快速预览"));
        auto remove=menu.addAction(tr("移除整个定标产品（保留文件）"));
        auto a=menu.exec(mTree->viewport()->mapToGlobal(pos));
        if(a==quick)emit backscatterQuick(item->data(0,BackPath).toString());
        if(a==remove)onRemoveLayer();
        return;
    }
    auto owner=item->data(0,TerrainOwner).toString();
    if(!owner.isEmpty()){
        mTree->setCurrentItem(item);
        auto group=item->parent()?item->parent():item;
        const bool shown=group->checkState(0)==Qt::Checked;
        menu.addAction(shown?tr("隐藏产品（保留子图层选择）"):tr("显示产品"),this,[group,shown]{
            group->setCheckState(0,shown?Qt::Unchecked:Qt::Checked);
        });
        for(int i=0;i<group->childCount();++i){
            auto child=group->child(i);
            if(child->data(0,Qt::UserRole).toString()==owner)
                menu.addAction(tr("仅显示主高程（本产品）"),this,[this,child]{soloBand(child);});
            else if(child->data(0,Qt::UserRole).toString().isEmpty())
                menu.addAction(tr("查看产品元数据"),this,[this,child]{mTree->setCurrentItem(child);});
        }
        if(item->parent()&&!id.isEmpty()&&id!=owner)menu.addAction(tr("仅显示此图层"),this,[this,item]{soloBand(item);});
        menu.addAction(tr("缩放到地形产品"),this,[this,owner]{emit zoomToLayerRequested(owner);});
        menu.addAction(tr("使用产品坐标系显示"),this,[this,owner]{emit matchProductCrs(owner,false);});
        menu.addAction(tr("缩放到产品并匹配坐标系"),this,[this,owner]{emit matchProductCrs(owner,true);});
        menu.addAction(tr("检查 UTM 分带与适用范围…"),this,[this,owner]{emit inspectProductUtm(owner);});
        menu.addAction(tr("高程转换与输出…"),this,[this,owner]{emit exportElevation(owner);});
        menu.addAction(tr("高程设置…"),this,[this,owner]{emit configureElevation(owner);});
        menu.addSeparator();
        menu.addAction(tr("移除整个地形产品（保留文件）"),this,&LayerPanel::onRemoveLayer);
        menu.exec(mTree->viewport()->mapToGlobal(pos));return;
    }
    if(item->data(0,RadarRole).isValid()){
        mTree->setCurrentItem(item);
        auto root=item;while(root->parent())root=root->parent();
        auto product=root->data(0,RadarRole).toString();
        QAction* exportAction=product.endsWith("burst.qsar")?menu.addAction(IconManager::icon("project/file-export"), tr("导出 Burst 质量包")):nullptr;
        auto remove=menu.addAction(tr("移除雷达产品（保留磁盘文件）"));
        auto choice=menu.exec(mTree->viewport()->mapToGlobal(pos));
        if(choice==remove)onRemoveLayer();
        else if(exportAction&&choice==exportAction){
            try{QMessageBox::information(this,tr("质量包已生成"),stage::archive(product));}
            catch(const std::exception& e){QMessageBox::warning(this,tr("导出失败"),QString::fromUtf8(e.what()));}
        }
        return;
    }
    mTree->setCurrentItem(item);
    if(item->parent())menu.addAction(IconManager::icon("map/eye"), item->childCount()?tr("仅显示当前极化"):tr("仅显示当前波段（本产品）"),this,[this,item]{soloBand(item);});
    auto top=item->parent()?item->parent():item;
    if(top->text(1).startsWith(tr("地理编码"))){
        menu.addAction(tr("临时对照 · 下一地理编码产品   F7"),this,[this]{compareMaps();});
        menu.addAction(IconManager::icon("map/eye"), tr("恢复对照前可见性   F8"),this,[this]{compareMaps(true);});
    }
    QAction* actZoom = menu.addAction(IconManager::icon("map/zoom-in"), QStringLiteral("缩放到图层"));
    menu.addSeparator();
    QAction* actRemove = nullptr;
    QAction* actUp     = menu.addAction(QStringLiteral("上移"));
    QAction* actDown   = menu.addAction(QStringLiteral("下移"));
    menu.addSeparator();
    actRemove = menu.addAction(QStringLiteral("移除"));

    if (id == "__group__") {
        actRemove->setText(item->parent()?tr("移除当前极化"):tr("移除整个产品"));
    }

    QAction* elevation=nullptr;
    if(!item->parent() && id!="__group__")
        elevation=menu.addAction(IconManager::icon("terrain/mountain"), QStringLiteral("DEM / DSM 属性…"));
    QAction* selected = menu.exec(mTree->viewport()->mapToGlobal(pos));
    if (!selected) return;

    if(selected==elevation){emit configureElevation(id);return;}
    if (selected == actZoom)
        onZoomToLayer();
    else if (selected == actUp)
        onMoveUp();
    else if (selected == actDown)
        onMoveDown();
    else if (selected == actRemove)
        onRemoveLayer();
}

// ── 分组管理 ──
QTreeWidgetItem* LayerPanel::ensureGroup(const QString& groupName)
{
    for (int i = 0; i < mTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = mTree->topLevelItem(i);
        if (!item->data(0,TerrainOwner).isValid() && item->data(0, Qt::UserRole).toString() == "__group__"
            && item->text(1) == groupName)
            return item;
    }

    auto* group = new QTreeWidgetItem();
    group->setCheckState(0, Qt::Checked);
    group->setIcon(1, IconManager::icon("map/stack-2"));
    group->setText(1, groupName);group->setToolTip(1,groupName);
    group->setText(2, QStringLiteral("地图"));
    group->setData(0, Qt::UserRole, "__group__");
    group->setFlags(group->flags() | Qt::ItemIsUserCheckable);
    QFont f = group->font(1);
    f.setBold(true);
    group->setFont(1, f);
    group->setBackground(1, QColor("#E8ECF0"));
    group->setBackground(2, QColor("#E8ECF0"));
    group->setExpanded(true);
    mTree->insertTopLevelItem(0, group);
    return group;
}

// ── 图层加载 ──
void LayerPanel::onLayerLoaded(const QString& id, const QString& name,
                               const QString& type, const QString& groupName,bool visible)
{
    // 检查重复
    for (int i = 0; i < mTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* top = mTree->topLevelItem(i);
        if (top->data(0, Qt::UserRole).toString() == id) return;
        for (int j = 0; j < top->childCount(); ++j) {
            if (top->child(j)->data(0, Qt::UserRole).toString() == id) return;
        }
    }

    auto* item = new QTreeWidgetItem();
    item->setCheckState(0, visible?Qt::Checked:Qt::Unchecked);
    item->setText(1, name);
    item->setToolTip(1,name);
    item->setText(2, type);
    if(!groupName.isEmpty()&&name.startsWith("S1_")){
        QString label=type;
        if(name.contains("_color"))label=tr("彩色干涉图");
        else if(name.contains("_corr"))label=tr("集中度");
        else if(name.contains("_unw_phase"))label=tr("解缠相位");
        else if(name.contains("_wrapped_phase"))label=tr("缠绕相位");
        item->setText(1,name.section('_',1,1)+"  "+label);
        if(name.contains("_los_")){
            item->setToolTip(2,type);
            item->setText(2,QString());
        }
    }
    item->setData(0, Qt::UserRole, id);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);

    if (groupName.isEmpty()) {
        mTree->insertTopLevelItem(0, item);
    } else {
        QTreeWidgetItem* group = ensureGroup(groupName);
        group->addChild(item);
    }
}

// ── 图层移除 ──
void LayerPanel::onLayerRemoved(const QString& id)
{
    for (int i = 0; i < mTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = mTree->topLevelItem(i);
        if(item->data(0,SarOwner).isValid()){
            for(auto leaf:leaves(item))if(leaf->data(0,Qt::UserRole).toString()==id){
                auto p=leaf->parent();delete leaf;
                if(p!=item&&!p->childCount())delete p;
                if(!item->childCount())delete item;
                return;
            }
            continue;
        }
        if (item->data(0,TerrainOwner).toString()==id || item->data(0, Qt::UserRole).toString() == id) {
            delete mTree->takeTopLevelItem(i);
            return;
        }
        for (int j = 0; j < item->childCount(); ++j) {
            QTreeWidgetItem* child = item->child(j);
            if (child->data(0, Qt::UserRole).toString() == id) {
                delete item->takeChild(j);
                if (item->childCount() == 0)
                    delete mTree->takeTopLevelItem(i);
                return;
            }
        }
    }
}

void LayerPanel::onLayerError(const QString& errorMsg)
{
    Q_UNUSED(errorMsg);
}

void LayerPanel::setTerrainCaption(const QString& id,const QString& caption,const QString& path){
    QSignalBlocker guard(mTree);
    for(QTreeWidgetItemIterator it(mTree);*it;++it){
        auto item=*it;
        if(item->data(0,Qt::UserRole).toString()!=id)continue;
        if(item->parent()&&item->data(0,TerrainOwner).isValid())item=item->parent();
        item->setText(1,caption);
        item->setToolTip(1,caption+"\n"+path);
        return;
    }
}

bool LayerPanel::canAttachTerrain(const QString& id)const{
    for(int i=0;i<mTree->topLevelItemCount();++i)
        if(mTree->topLevelItem(i)->data(0,Qt::UserRole)==id)return true;
    return false;
}
bool LayerPanel::hasTerrainProduct(const QString& id)const{
    for(int i=0;i<mTree->topLevelItemCount();++i)
        if(mTree->topLevelItem(i)->data(0,TerrainOwner).toString()==id)return true;
    return false;
}

void LayerPanel::attachTerrainProduct(const terrain::TerrainProductNode& product){
    if(product.id.isEmpty()||hasTerrainProduct(product.id))return;
    for(int i=0;i<mTree->topLevelItemCount();++i){
        auto main=mTree->topLevelItem(i);
        if(main->data(0,Qt::UserRole)!=product.id)continue;
        QSignalBlocker guard(mTree);
        bool current=mTree->currentItem()==main;
        auto group=new QTreeWidgetItem;
        group->setData(0,Qt::UserRole,"__group__");
        group->setData(0,TerrainOwner,product.id);
        group->setFlags(group->flags()&~Qt::ItemIsDropEnabled&~Qt::ItemIsDragEnabled);
        group->setText(1,product.caption);group->setToolTip(1,product.path);
        group->setIcon(1,IconManager::icon("terrain/mountain"));
        group->setCheckState(0,main->checkState(0));
        if(main->checkState(0)!=Qt::Checked)group->setText(2,tr("已隐藏"));
        mTree->takeTopLevelItem(i);
        mTree->insertTopLevelItem(i,group);
        auto bind=[&](QTreeWidgetItem* node){
            node->setData(0,TerrainOwner,product.id);
            node->setFlags(node->flags()&~Qt::ItemIsDropEnabled&~Qt::ItemIsDragEnabled);
        };
        for(const auto& band:product.bands){
            if(band.id.isEmpty())continue;
            auto item=new QTreeWidgetItem(group);bind(item);
            item->setData(0,Qt::UserRole,band.id);item->setCheckState(0,Qt::Unchecked);
            item->setText(1,band.label);item->setToolTip(1,band.path);
        }
        group->addChild(main);bind(main);
        main->setText(1,tr("主高程"));main->setText(2,product.kind);
        main->setToolTip(1,product.path);
        auto meta=new QTreeWidgetItem(group);bind(meta);
        meta->setFlags(meta->flags()&~Qt::ItemIsUserCheckable);
        meta->setText(1,tr("产品元数据"));
        meta->setIcon(1,style()->standardIcon(QStyle::SP_FileDialogDetailedView));
        meta->setToolTip(1,(product.documents+product.issues).join("\n"));
        if(!product.issues.isEmpty())meta->setText(2,tr("有未关联文件"));
        group->setExpanded(true);
        if(current)mTree->setCurrentItem(main);
        return;
    }
}

void LayerPanel::focusTerrain(const QString& id,const QString& kind){
    if(hasTerrainProduct(id)){
        for(QTreeWidgetItemIterator it(mTree);*it;++it)if((*it)->data(0,Qt::UserRole)==id){
            {QSignalBlocker guard(mTree);(*it)->setText(2,kind);mTree->setCurrentItem(*it);}
            emit layerSelectionChanged(id);return;
        }
    }
    for(int i=0;i<mTree->topLevelItemCount();++i){
        auto item=mTree->topLevelItem(i);
        if(item->data(0,Qt::UserRole).toString()!=id)continue;
        {QSignalBlocker guard(mTree);item->setText(2,kind);mTree->setCurrentItem(item);}
        emit layerSelectionChanged(id);return;
    }
}

void LayerPanel::focusBurst(QString path){
    for(QTreeWidgetItemIterator it(mTree);*it;++it)
        if(!(*it)->childCount()&&(*it)->data(0,RadarRole).toString()==path){
            mTree->setCurrentItem(*it);mTree->scrollToItem(*it);emit radarActivated();return;
        }
}
