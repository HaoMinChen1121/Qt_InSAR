#include "ui/Map/SarMeasurement.h"
#include "ui/Metadata/SarMetadataPanel.h"
#include "io/SAFE/S1Inventory.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QTreeWidget>
#include <QHeaderView>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QMenu>
#include <QShortcut>
#include <QPlainTextEdit>
#include <QDialog>

SarMetadataPanel::SarMetadataPanel(QWidget* parent):QWidget(parent){
    auto box=new QVBoxLayout(this);
    box->setContentsMargins(5,5,5,5);
    title=new QLabel;
    title->setTextFormat(Qt::PlainText);
    title->setWordWrap(true);
    title->setStyleSheet("background:#e6f1fa;color:#205582;padding:6px;font-weight:bold");
    search=new QLineEdit;
    search->setPlaceholderText(tr("搜索分组、属性或值"));
    search->setClearButtonEnabled(true);
    tree=new QTreeWidget;
    tree->setColumnCount(2);
    tree->setHeaderLabels({tr("属性"),tr("值")});
    setMinimumWidth(360);
    tree->header()->setSectionResizeMode(0,QHeaderView::ResizeToContents);
    tree->setWordWrap(true);
    tree->setUniformRowHeights(false);
    tree->setIndentation(12);
    tree->setAlternatingRowColors(true);
    tree->setTextElideMode(Qt::ElideNone);
    box->addWidget(title);box->addWidget(search);box->addWidget(tree);
    auto preview=new QPushButton("浏览当前波段 · 雷达方向");box->addWidget(preview);
    connect(preview,&QPushButton::clicked,this,[this]{
        auto b=product.find(raster);
        if(b)for(auto v:rows)if(product.matches(*b,v.toObject())){sarMeasurement::browse(this,v.toObject());return;}
        QMessageBox::information(this,"雷达浏览","请选择已匹配 SAFE 注释的 SLC 或 GRD 波段");
    });
    auto remember=[this](QTreeWidgetItem* g){
        if(!g->parent()&&search->text().trimmed().isEmpty())g->setData(0,Qt::UserRole,g->isExpanded());
    };
    connect(tree,&QTreeWidget::itemExpanded,this,remember);
    connect(tree,&QTreeWidget::itemCollapsed,this,remember);
    connect(search,&QLineEdit::textChanged,this,&SarMetadataPanel::filter);
    auto copy=new QShortcut(QKeySequence::Copy,tree);
    copy->setContext(Qt::WidgetShortcut);
    connect(copy,&QShortcut::activated,this,[this]{
        auto i=tree->currentItem();
        if(i&&i->parent())QApplication::clipboard()->setText(i->data(1,Qt::UserRole).toString());
    });
    auto view=[this](QTreeWidgetItem* i){
        if(!i||!i->parent())return;
        auto d=new QDialog(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->setWindowTitle(i->text(0));
        auto text=new QPlainTextEdit(i->data(1,Qt::UserRole).toString(),d);
        text->setReadOnly(true);
        (new QVBoxLayout(d))->addWidget(text);
        d->resize(510,220);d->show();
    };
    connect(tree,&QTreeWidget::itemDoubleClicked,this,view);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree,&QWidget::customContextMenuRequested,this,[this,view](QPoint p){
        auto i=tree->itemAt(p);
        if(!i||!i->parent())return;
        QPersistentModelIndex index=tree->model()->index(i->parent()->indexOfChild(i),0,
            tree->model()->index(tree->indexOfTopLevelItem(i->parent()),0));
        QMenu menu;
        auto copyValue=menu.addAction(tr("复制值"));
        auto full=menu.addAction(tr("查看完整值"));
        auto a=menu.exec(tree->viewport()->mapToGlobal(p));
        if(!index.isValid())return;
        if(a==copyValue)QApplication::clipboard()->setText(i->data(1,Qt::UserRole).toString());
        if(a==full)view(i);
    });
    clearMetadata();
}
void SarMetadataPanel::clearMetadata(){
    ++generation;product=SarProductModel{};rows={};ipf.clear();status.clear();
    tree->clear();search->clear();title->setText(tr("未选择 SAR 产品"));
}
void SarMetadataPanel::showOrbit(const QString& value){orbit=value;render();}
void SarMetadataPanel::display(const SarProductModel& next,QString path,QString summary,bool reload){
    const bool changed=reload||next.source!=product.source;
    product=next;raster=path;orbit=summary;
    if(changed){
        const auto token=++generation;
        rows={};ipf.clear();status.clear();beginUtc.clear();endUtc.clear();
        if(product.sentinel()&&(product.type()=="SLC"||product.type()=="GRD")){
            status=tr("正在核查 SAFE 注释…");
            auto w=new QFutureWatcher<s1meta::Inventory>(this);
            connect(w,&QFutureWatcher<s1meta::Inventory>::finished,this,[this,w,token]{
                w->deleteLater();
                if(token!=generation)return;
                const auto result=w->result();
                status=result.error;ipf=result.ipf;
                beginUtc=result.period.start;endUtc=result.period.stop;
                if(status.isEmpty())rows=result.bands;
                render();
            });
            w->setFuture(QtConcurrent::run([source=next.source]{
                try{return s1meta::Inventory::read(source);}
                catch(...){s1meta::Inventory out;out.error="SAFE 核查失败";return out;}
            }));
        }
    }
    render();
}
void SarMetadataPanel::filter(){
    const auto q=search->text().trimmed();
    for(int n=0;n<tree->topLevelItemCount();++n){
        auto g=tree->topLevelItem(n);bool any=false;
        for(int k=0;k<g->childCount();++k){
            auto i=g->child(k);
            bool hit=(g->text(0)+" "+i->text(0)+" "+i->text(1)).contains(q,Qt::CaseInsensitive);
            i->setHidden(!hit);any|=hit;
        }
        g->setHidden(!any);
        g->setExpanded(q.isEmpty()?g->data(0,Qt::UserRole).toBool():any);
    }
}
void SarMetadataPanel::setCanvasOrder(const QStringList& paths){
    canvasOrder=paths;refreshTitle();
}
void SarMetadataPanel::refreshTitle(){
    if(product.source.isEmpty())return;
    auto b=product.find(raster);
    QString text=product.caption();
    if(b){
        text+="\n选中 "+b->polarization+" · "+b->subSwath;
        QStringList pols;
        for(const auto& path:canvasOrder){
            auto v=product.find(path);
            if(v&&v->subSwath==b->subSwath&&!pols.contains(v->polarization))pols<<v->polarization;
        }
        text+=canvasOrder.contains(raster)?"（已启用）":"（已隐藏）";
        text+="\n同条带从上到下  "+(pols.isEmpty()?tr("无可见波段"):pols.join(" → "));
    }
    title->setText(text);
}
void SarMetadataPanel::render(){
    if(product.source.isEmpty())return;
    QMap<QString,bool> open;
    for(int n=0;n<tree->topLevelItemCount();++n){
        auto g=tree->topLevelItem(n);open[g->text(0)]=search->text().trimmed().isEmpty()?g->isExpanded():g->data(0,Qt::UserRole).toBool();
    }
    tree->clear();
    QTreeWidgetItem* g=nullptr;
    auto group=[&](QString name,bool expanded=false){
        g=new QTreeWidgetItem(tree,{name});g->setFirstColumnSpanned(true);
        g->setBackground(0,QColor("#e4eef6"));g->setForeground(0,QColor("#174c79"));
        g->setData(0,Qt::UserRole,open.value(name,expanded));
    };
    auto add=[&](QString key,QString value){
        if(value.isEmpty())value=tr("未提供");
        const auto original=value;
        if(key.endsWith("UTC")&&value.contains('T'))value.replace("T","\n");
        auto i=new QTreeWidgetItem(g,{key,value});i->setToolTip(0,key);i->setToolTip(1,original);i->setData(1,Qt::UserRole,original);
    };
    auto num=[](double v){return v>0?QString::number(v,'g',12):QString();};
    const auto& s=product.sensor;
    const auto b=product.find(raster);
    QJsonObject row;
    if(b)for(auto v:rows)if(product.matches(*b,v.toObject())){row=v.toObject();break;}
    auto field=[&](QString label,QString key){
        auto v=row.value(key);
        if(v.isDouble()&&(label.endsWith(" m")||label.endsWith(" °")||label.endsWith(" Hz")))
            add(label,QString::number(v.toDouble(),'f',6));
        else add(label,v.isDouble()?QString::number(v.toDouble(),'g',12):v.toVariant().toString());
    };
    refreshTitle();
    group("产品概览",true);
    if(b)add("同条带几何核验",sarMeasurement::audit(row,rows));
    add("传感器",s.sensorType);add("产品类型",product.type());add("成像模式",s.acquisitionMode);
    add("处理级别",product.level());add("极化",s.polarizations.join(" / "));
    add("整景时间来源",beginUtc.isEmpty()?(status.contains("正在")?"正在核查":"读取器回退值（非清单核验）"):"manifest.safe / acquisitionPeriod");
    add("整景开始 UTC",beginUtc.isEmpty()?s.acquisitionStart.toUTC().toString(Qt::ISODateWithMs):beginUtc);
    add("整景结束 UTC",endUtc.isEmpty()?s.acquisitionStop.toUTC().toString(Qt::ISODateWithMs):endUtc);
    add("波段数",QString::number(product.bands.size()));
    if(product.sentinel()){
        add("IPF",ipf);
        add("注释核查",!status.isEmpty()?status:row.isEmpty()?"当前波段未匹配":"当前波段已匹配");
    }
    group("当前波段",true);
    if(b){
        add("极化 / 子条带",b->polarization+" / "+b->subSwath);
        add("数据类型",b->dataType);
        if(b->rasterSize.isValid())add("宽 × 高",QString("%1 × %2").arg(b->rasterSize.width()).arg(b->rasterSize.height()));
        if(!row.isEmpty()){
            field("投影方式","projection");field("像元值","value");
            const auto from=s1meta::SafePeriod::normalized(row["start"].toString());
            const auto to=s1meta::SafePeriod::normalized(row["stop"].toString());
            add("波段开始 UTC",from);add("波段结束 UTC",to);
            if(from.isEmpty()||to<from)add("时间提示","波段时间缺失或顺序异常");
            else if(!beginUtc.isEmpty()&&(from<beginUtc||to>endUtc))add("时间提示","波段超出清单时段，请复核");
            field("距离采样 m","rangeSpacing");field("方位采样 m","azSpacing");
            if(b->rasterSize.isValid()&&b->rasterSize!=QSize(row["width"].toInt(),row["height"].toInt()))
                add("尺寸警告","描述符与 XML 不一致");
        }else{
            add("距离采样 m",num(b->rangeSpacing));add("方位采样 m",num(b->azimuthSpacing));
        }
        if(product.type()=="GRD"){
            add("产品近斜距 m",num(s.nearRange));add("产品远斜距 m",num(s.farRange));
        }
        if(product.type()=="SLC"){
            add("近斜距 m",num(b->nearRange));
            if(b->nearRange>0&&b->rangeSpacing>0&&b->rasterSize.width()>0)
                add("远斜距 m",num(b->nearRange+(b->rasterSize.width()-1)*b->rangeSpacing));
        }
    }
    group("轨道与定位",true);
    add("轨道方向",s.orbitDirection);add("相对轨道",num(s.relativeOrbit));add("绝对轨道",num(s.absoluteOrbit));
    add("任务轨道",orbit.isEmpty()?"尚无任务选择记录":orbit);
    if(!orbit.isEmpty()){
        if(orbit.contains("POEORB",Qt::CaseInsensitive))add("外部轨道","精密轨道 POEORB");
        else if(orbit.contains("RESORB",Qt::CaseInsensitive))add("外部轨道","恢复轨道 RESORB");
    }
    if(!row.isEmpty()){
        field("内置向量数","orbitVectors");field("定位格网点","grid");
        field("最小入射角 °","minAngle");field("最大入射角 °","maxAngle");
    }
    group("雷达与采样");
    add("中心频率 Hz",num(s.centerFreq));add("波长 m",num(s.wavelength));
    if(!row.isEmpty()){
        field("方位行间隔 s","intervalSeconds");field("方位行率 Hz","lineRate");
        field("XML 方位频率 Hz","azimuthFrequency");field("时间核查","timeCheck");field("原始 PRF Hz","prf");
        if(product.type()=="SLC"){
            group("SLC · Burst");field("Burst 数","bursts");field("每段行数","linesPerBurst");field("每行采样","samplesPerBurst");
        }else{
            group("GRD · 地距转换");field("SRGR 标志","srgrFlag");field("GRSR 记录","grsr");
        }
        group("处理与质量资源");
        field("视数与带宽","processing");field("热噪声已校正","thermal");field("RFI 模式","rfiMode");
        field("定标关联","calibration");field("定标向量","calVectors");field("噪声关联","noise");
        field("距离噪声向量","rangeVectors");field("方位噪声向量","azVectors");field("RFI 关联","rfi");
    }else add(product.sentinel()?"产品行率 Hz":"PRF Hz",num(s.prf));
    group("文件与来源");add("产品路径",product.source);add("波段路径",raster);
    if(!row.isEmpty())field("主注释","file");
    filter();
    tree->resizeColumnToContents(0);
}
