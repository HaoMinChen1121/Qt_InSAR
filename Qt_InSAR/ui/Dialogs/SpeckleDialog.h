#pragma once
#include "ui/Map/GrdWorkbench.h"
#include "services/grd/Speckle.h"
#include <QDoubleSpinBox>
namespace speckle {
inline QString dialog(QWidget* parent,const backscatter::Product& p,const backscatter::Band& b){
    QDialog d(parent);d.setWindowTitle("相干斑滤波");QFormLayout form(&d);
    form.addRow("当前波段",new QLabel(b.pol+" · "+b.caption+"  线性功率"));
    QComboBox method,size;method.addItems(names());method.setCurrentIndex(Lee);
    for(int i=3;i<=15;i+=2)size.addItem(QString("%1 × %1").arg(i),i);
    size.setCurrentIndex(1);
    QDoubleSpinBox looks,damping;looks.setRange(1,100);looks.setValue(4.4);
    damping.setRange(.01,100);damping.setValue(1);
    form.addRow("算法",&method);form.addRow("窗口",&size);form.addRow("等效视数（手动）",&looks);form.addRow("阻尼系数",&damping);
    auto update=[&]{
        int m=method.currentIndex();size.setEnabled(m!=Refined);
        if(m==Refined)size.setCurrentIndex(2);
        looks.setEnabled(m==Lee||m==Enhanced||m==Refined);
        damping.setEnabled(m==Enhanced||m==Frost);
    };
    QObject::connect(&method,&QComboBox::currentTextChanged,&d,update);update();
    form.addRow(new QLabel("仅处理当前波段，保留原格网与无效中心。\nRefined Lee 使用 7×7，局部样本不足时用手动视数。"));
    QPushButton start("选择输出目录并开始");form.addRow(&start);
    QObject::connect(&start,&QPushButton::clicked,&d,&QDialog::accept);
    if(!d.exec())return {};
    auto folder=QFileDialog::getExistingDirectory(parent,"输出目录",QFileInfo(p.manifest).absolutePath());
    if(folder.isEmpty())return {};
    Options o{Method(method.currentIndex()),size.currentData().toInt(),looks.value(),damping.value()};
    grd::Progress progress;QString error;
    QDialog busy(parent);busy.setWindowTitle(method.currentText());QVBoxLayout layout(&busy);
    QProgressBar bar;bar.setMinimumWidth(340);QPushButton cancel("取消");layout.addWidget(&bar);layout.addWidget(&cancel);
    QTimer timer;QFutureWatcher<QString> watcher;
    QObject::connect(&timer,&QTimer::timeout,&busy,[&]{bar.setValue(progress.percent.load());});timer.start(120);
    QObject::connect(&cancel,&QPushButton::clicked,&busy,[&]{progress.cancel=true;cancel.setEnabled(false);});
    QObject::connect(&watcher,&QFutureWatcher<QString>::finished,&busy,&QDialog::accept);
    watcher.setFuture(QtConcurrent::run([&,path=p.manifest,band=b.path]()->QString{
        try{return run(path,band,folder,o,progress);}
        catch(const std::exception& e){error=QString::fromUtf8(e.what());}
        catch(...){error="滤波任务异常";}return {};
    }));
    if(!busy.exec())progress.cancel=true;
    watcher.waitForFinished();
    if(!error.isEmpty()&&!progress.cancel)QMessageBox::warning(parent,"滤波失败",error);
    return watcher.result();
}
}
