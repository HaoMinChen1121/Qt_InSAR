#include "io/Terrain/TerrainProfileStore.h"
#pragma once
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include "algorithms/Terrain/VerticalExport.h"
#include <QCheckBox>
#include <QEventLoop>

namespace terrain {
inline QString showVerticalExport(QWidget* parent,QString path){
    ExportOptions o;o.path=path;
    if(path.isEmpty()||!terrain::ProfileStore::load(path,o.input)||!o.input.ready()){
        QMessageBox::information(parent,"高程转换","请先选择主高程并完成高程设置。");return {};
    }
    QDialog dlg(parent);dlg.setWindowTitle("DEM / DSM · 高程转换与标准化输出");
    auto form=new QFormLayout(&dlg);
    auto file=new QLabel(QFileInfo(path).fileName());file->setToolTip(path);file->setWordWrap(true);
    form->addRow("输入地形",file);
    form->addRow("输入基准",new QLabel(VerticalReference::name(o.input.datum)));
    auto target=new QComboBox;
    for(QString d:QStringList{"ellipsoid","EGM96","EGM2008"})target->addItem(VerticalReference::name(d),d);
    form->addRow("输出基准",target);
    auto method=new QLabel;method->setWordWrap(true);form->addRow("转换方式",method);
    auto update=[&]{
        o.target=target->currentData().toString();
        method->setText((o.input.needsGrid()?QStringLiteral("按输入格网换算为椭球高"):QStringLiteral("直接读取椭球高，不叠加改正"))+
            (o.target=="ellipsoid"?QStringLiteral("。"):QStringLiteral("，再减去资源库中 %1 格网的大地水准面高。").arg(o.target)));
    };
    QObject::connect(target,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,update);update();
    auto format=new QComboBox;format->addItems({"GeoTIFF · DEFLATE","COG · DEFLATE"});
    auto type=new QComboBox;type->addItems({"Float32 · 米","Float64 · 米"});
    form->addRow("文件格式",format);form->addRow("数据类型",type);
    auto directory=new QLineEdit(QSettings().value("terrain/exportParent",QFileInfo(path).absolutePath()).toString());
    auto browse=new QPushButton("输出目录…");form->addRow(browse,directory);
    QObject::connect(browse,&QPushButton::clicked,&dlg,[&]{
        auto d=QFileDialog::getExistingDirectory(&dlg,"选择输出目录",directory->text());
        if(!d.isEmpty())directory->setText(d);
    });
    auto load=new QCheckBox("完成后加载新地形，保留原处理地形");load->setChecked(true);form->addRow(load);
    auto note=new QLabel("保持水平坐标系与像元位置。无效像元写为 NaN。每次新建成果目录，包含 TIFF、地形清单、质检与转换记录。");
    note->setWordWrap(true);form->addRow(note);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("开始转换");buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    form->addRow(buttons);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    dlg.resize(560,350);
    if(dlg.exec()!=QDialog::Accepted)return {};
    o.parent=directory->text().trimmed();o.fp64=type->currentIndex()==1;o.cog=format->currentIndex()==1;
    ExportProgress state;
    QProgressDialog progress("正在核验格网并转换高程…","取消",0,100,parent);
    progress.setWindowModality(Qt::ApplicationModal);progress.setWindowTitle("地形标准化");
    QFutureWatcher<ExportResult> watcher;QEventLoop loop;QTimer tick;
    QObject::connect(&progress,&QProgressDialog::canceled,&loop,[&]{state.cancel=true;});
    QObject::connect(&tick,&QTimer::timeout,&loop,[&]{if(!state.cancel)progress.setValue(state.percent.load());});
    QObject::connect(&watcher,&QFutureWatcherBase::finished,&loop,&QEventLoop::quit);
    progress.show();tick.start(150);
    watcher.setFuture(QtConcurrent::run([o,&state]{return exportHeight(o,state);}));
    if(!watcher.isFinished())loop.exec();
    tick.stop();auto r=watcher.result();progress.close();
    if(!r.error.isEmpty()){
        if(!state.cancel)QMessageBox::warning(parent,"转换未完成",r.error);
        return {};
    }
    QSettings().setValue("terrain/exportParent",o.parent);
    QMessageBox::information(parent,"转换完成",QString("有效像元 %1，缺失 %2\n高程范围 %3 ～ %4 米\n%5")
        .arg(r.quality["valid"].toDouble(),0,'f',0).arg(r.quality["noData"].toDouble(),0,'f',0)
        .arg(r.quality["minM"].toDouble(),0,'f',3).arg(r.quality["maxM"].toDouble(),0,'f',3).arg(r.file));
    if(!load->isChecked())return {};
    if(!terrain::ProfileStore::save(r.file,r.output)){QMessageBox::warning(parent,"自动加载","成果已写入，本机配置保存失败，请打开 terrain.qsar。");return {};}
    return r.file;
}
}
