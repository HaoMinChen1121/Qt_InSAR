#pragma once
#include "dataaccess/annotation/S1Inventory.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace s1meta {
inline void show(QWidget* parent){
    auto path=QFileDialog::getOpenFileName(parent,"选择 Sentinel-1 产品 ZIP 或 SAFE 内的 manifest.safe",{},
        "Sentinel-1 (*.zip manifest.safe)");
    if(path.isEmpty())return;
    QDialog dlg(parent);dlg.setWindowTitle("Sentinel-1 · SLC / GRD 元数据核查");dlg.resize(860,680);
    auto layout=new QVBoxLayout(&dlg);
    auto status=new QLabel("读取清单与波段注释…");status->setWordWrap(true);status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    auto bar=new QHBoxLayout;layout->addLayout(bar);
    auto bands=new QComboBox;bar->addWidget(bands);
    auto search=new QLineEdit;search->setPlaceholderText("筛选属性或值");bar->addWidget(search,1);
    auto copy=new QPushButton("复制值");auto save=new QPushButton("导出全部 JSON");save->setEnabled(false);
    bar->addWidget(copy);bar->addWidget(save);
    auto tree=new QTreeWidget;layout->addWidget(tree);tree->setHeaderLabels({"属性","值"});tree->setColumnWidth(0,250);
    tree->setWordWrap(true);tree->setAlternatingRowColors(true);
    auto note=new QLabel("核查范围为 XML 及关联文件头。未读取 TIFF 像元，也未校验 LUT 数值或执行定标。");
    note->setWordWrap(true);layout->addWidget(note);
    Inventory data;
    auto render=[&]{
        tree->clear();if(bands->currentIndex()<0)return;
        auto row=data.bands.at(bands->currentIndex()).toObject();
        QTreeWidgetItem* section=nullptr;
        auto group=[&](QString title){section=new QTreeWidgetItem(tree,QStringList{title});section->setExpanded(true);};
        auto field=[&](QString label,QString key){
            QString value=row[key].toVariant().toString();if(value.isEmpty())value="未提供";
            if(!(label+" "+key+" "+value).contains(search->text().trimmed(),Qt::CaseInsensitive))return;
            auto item=new QTreeWidgetItem(section,QStringList{label,value});item->setToolTip(1,value);
            item->setToolTip(0,key);
        };
        group("产品身份");field("主注释","file");field("卫星","mission");field("产品","type");field("条带 / 极化 / 影像编号","key");
        field("绝对轨道","orbit");field("起始 UTC","start");field("结束 UTC","stop");
        group("影像与几何");field("投影","projection");field("像元类型","value");field("列数","width");field("行数","height");
        field("距离向像元间距 (m)","rangeSpacing");field("方位向像元间距 (m)","azSpacing");
        field("时间核查","timeCheck");field("行间隔 (s)","intervalSeconds");field("XML 方位频率 (Hz)","azimuthFrequency");field("输出行采样率 (Hz)","lineRate");field("发射 PRF (Hz)","prf");
        field("轨道状态向量数","orbitVectors");field("定位网格点数","grid");
        field("网格最小入射角 (°)","minAngle");field("网格最大入射角 (°)","maxAngle");
        if(row["type"]=="SLC"){
            field("Burst 数量","bursts");field("每 Burst 行数","linesPerBurst");field("每 Burst 列数","samplesPerBurst");
        }else field("地距转斜距系数组数","grsr");
        group("处理历史与辅助文件");field("视数与带宽（距离 / 方位）","processing");
        field("已做斜距转地距","srgrFlag");field("已做热噪声校正","thermal");
        field("定标 XML","calibration");field("定标向量数","calVectors");field("噪声 XML","noise");
        field("距离向噪声向量数","rangeVectors");field("方位向噪声向量数","azVectors");field("射频干扰 XML","rfi");field("干扰抑制策略","rfiMode");
        for(int i=0;i<tree->topLevelItemCount();++i){
            auto g=tree->topLevelItem(i);g->setHidden(!g->childCount());
        }
    };
    QObject::connect(search,&QLineEdit::textChanged,&dlg,render);
    QObject::connect(bands,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,render);
    QObject::connect(copy,&QPushButton::clicked,&dlg,[&]{if(auto i=tree->currentItem())if(i->parent())QApplication::clipboard()->setText(i->text(1));});
    QObject::connect(save,&QPushButton::clicked,&dlg,[&]{
        auto name=QFileDialog::getSaveFileName(&dlg,"保存核查结果","S1_metadata.json","JSON (*.json)");
        if(name.isEmpty())return;
        if(!name.endsWith(".json",Qt::CaseInsensitive)){name+=".json";if(QFileInfo::exists(name)){QMessageBox::warning(&dlg,"导出","目标已存在，请选择其他文件名");return;}}
        if(QFileInfo(name)==QFileInfo(path))return;
        auto bytes=QJsonDocument(QJsonObject{{"scope","XML headers and summaries only"},{"ipf",data.ipf},{"manifestStartUTC",data.period.start},{"manifestStopUTC",data.period.stop},{"bands",data.bands}}).toJson();
        QSaveFile file(name);
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())QMessageBox::warning(&dlg,"导出失败",file.errorString());
    });
    QFutureWatcher<Inventory> task;
    QObject::connect(&task,&QFutureWatcherBase::finished,&dlg,[&]{
        data=task.result();
        if(!data.error.isEmpty()){status->setText(data.error);return;}
        status->setText(QFileInfo(path).fileName()+"  ·  IPF "+data.ipf+"  ·  "+QString::number(data.bands.size())+" 个波段");
        for(auto v:data.bands)bands->addItem(v.toObject()["key"].toString());
        save->setEnabled(true);
    });
    task.setFuture(QtConcurrent::run([path]{return Inventory::read(path);}));
    dlg.exec();
}
}
