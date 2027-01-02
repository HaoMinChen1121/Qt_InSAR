#pragma once
#include "algorithms/Deformation/LosImport.h"
#include <QSettings>
#include <QStandardPaths>
#include <QFileDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
namespace losimport {
inline QString choose(QWidget* parent,bool separate){
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","LOS");
    auto start=settings.value("resultDir").toString();
    if(start.isEmpty()||!QDir(start).exists())start=QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    auto file=QFileDialog::getOpenFileName(parent,separate?"导入外部 LOS 位移":"打开 LOS 成果",start,
        separate?"LOS GeoTIFF (*.tif *.tiff)":"LOS 成果 (displacement.qsar *.tif *.tiff);;位移清单 (displacement.qsar);;LOS GeoTIFF (*.tif *.tiff)");
    if(file.isEmpty())return {};
    QFileInfo fi(file);
    settings.setValue("resultDir",fi.absolutePath());
    auto manifest=fi.suffix().toLower()=="qsar"?file:associated(file);
    if(separate&&fi.suffix().toLower()!="qsar")manifest.clear();
    if(!manifest.isEmpty()){validate(manifest);return manifest;}
    Info info;openRaster(file,info);
    QDialog dlg(parent);dlg.setWindowTitle("导入 LOS 位移 · 核实单位与方向");
    QFormLayout form(&dlg);
    auto label=new QLabel(fi.fileName());label->setTextFormat(Qt::PlainText);form.addRow(label);
    QComboBox unit,sign;
    unit.addItem("请选择单位","");
    for(QString u:QStringList{"mm","cm","m"})unit.addItem(u,u);
    sign.addItem("请选择正值方向","");sign.addItem("接近卫星","toward_satellite");sign.addItem("远离卫星","away_from_satellite");
    if(!info.unit.isEmpty()){unit.setCurrentIndex(unit.findData(info.unit));unit.setEnabled(false);}
    if(!info.positive.isEmpty()){sign.setCurrentIndex(sign.findData(info.positive));sign.setEnabled(false);}
    form.addRow("原始位移单位",&unit);form.addRow("原始正值方向",&sign);
    auto note=new QLabel("请确认输入为 LOS 位移，勿选择解缠相位、速率或掩膜。\n输出统一为毫米，正值接近卫星。仅按有效像元分析。\n下一步选择保存位置，自动新建目录，原文件保持不变。");
    form.addRow(note);
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    auto ok=buttons.button(QDialogButtonBox::Ok);ok->setText("选择保存位置…");
    buttons.button(QDialogButtonBox::Cancel)->setText("取消");
    auto update=[&]{ok->setEnabled(unit.currentIndex()>0&&sign.currentIndex()>0);};
    for(auto c:{&unit,&sign})QObject::connect(c,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,update);
    update();form.addRow(&buttons);
    QObject::connect(&buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
    QObject::connect(&buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    if(!dlg.exec())return {};
    auto folder=QFileDialog::getExistingDirectory(parent,"选择新建 LOS 成果的父目录",fi.absolutePath());
    if(folder.isEmpty())return {};
    auto u=unit.currentData().toString(),s=sign.currentData().toString();
    QProgressDialog wait("正在换算 LOS 位移并检查有效像元…","取消",0,0,parent);
    wait.setWindowModality(Qt::ApplicationModal);
    std::atomic_bool stop{false};
    QFutureWatcher<QString> watcher;
    QObject::connect(&wait,&QProgressDialog::canceled,&wait,[&]{stop=true;});
    QObject::connect(&watcher,&QFutureWatcherBase::finished,&wait,&QDialog::accept);
    QString error;
    watcher.setFuture(QtConcurrent::run([file,folder,u,s,&stop,&error]()->QString{
        try{return convert(file,folder,u,s,stop);}
        catch(const std::exception& e){error=QString::fromUtf8(e.what());return {};}
    }));
    if(!watcher.isFinished())wait.exec();
    if(!watcher.isFinished())stop=true;
    auto result=watcher.result();
    if(stop&&result.isEmpty())return {};
    ensure(!result.isEmpty(),error);
    return result;
}
}
