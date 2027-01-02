#pragma once
#include "services/grd/RdWarp.h"
#include "ui/Map/GrdWorkbench.h"
#include <QDesktopServices>
#include <QUrl>
#include <QCheckBox>
namespace grdrd {
class BusyDialog : public QDialog {
public:
    grd::Progress progress;
    using QDialog::QDialog;
    void reject() override {progress.cancel=true;setWindowTitle("正在取消，等待工作线程结束…");}
};
inline void runDialog(QWidget* parent,const Request& request,const QJsonObject& report){
    QDialog d(parent);d.setWindowTitle("Range-Doppler 几何地形校正");
    QFormLayout form(&d);
    QComboBox method,area,zone;
    method.addItems({"双线性（有效邻域）","最近邻"});
    area.addItems({"有效覆盖，缺高程写 NoData","整景严格检查","局部窗口（单分带）"});
    if(request.crop.isValid()){
        area.clear();area.addItem("源影像框选，缺高程写 NoData");
    }
    zone.addItem("全部规划分带",0);
    for(auto entry:report["grids"].toArray()){
        auto t=entry.toObject();int epsg=t["epsg"].toInt();
        zone.addItem(QString("EPSG:%1   %2 × %3").arg(epsg).arg(t["width"].toInt()).arg(t["height"].toInt()),epsg);
    }
    form.addRow("范围",&area);form.addRow("目标分带",&zone);form.addRow("线性功率重采样",&method);
    QCheckBox dual("VV + VH 共享几何"),predict("自适应方位时间初值");
    predict.setChecked(true);
    dual.setEnabled(report["geometryPassed"].toBool());
    form.addRow(&dual);form.addRow(&predict);
    QCheckBox rtc("RTC 验证版 · Beta⁰ → Gamma⁰、双角度与质量掩膜（需 ±3 km DEM）");
    rtc.setEnabled(report["geometryPassed"].toBool()&&report["layerType"]=="betaNought Linear");
    form.addRow(&rtc);
    QCheckBox global("全距离向扫描与雷达格网条带积分（实验，建议框选）");global.setEnabled(false);
    QObject::connect(&rtc,&QCheckBox::toggled,&global,&QWidget::setEnabled);form.addRow(&global);
    QCheckBox mesh("二维三角面投影积分（实验，需全距离向扫描）");mesh.setEnabled(false);form.addRow(&mesh);
    QObject::connect(&global,&QCheckBox::toggled,&mesh,&QWidget::setEnabled);
    QObject::connect(&rtc,&QCheckBox::toggled,&global,[&](bool on){if(!on)global.setChecked(false);});
    QSpinBox threads,x,y,w,h;
    threads.setRange(1,8);threads.setValue(2);form.addRow("工作线程",&threads);
    QHBoxLayout window;
    for(auto s:{&x,&y,&w,&h}){s->setRange(1,10000000);window.addWidget(s);}
    form.addRow("起始列、行、宽、高（从 1 开始）",&window);
    if(request.crop.isValid()){
        for(auto s:{&x,&y,&w,&h})s->hide();
        if(auto label=form.labelForField(&window))label->hide();
    }
    auto reset=[&]{
        bool local=area.currentIndex()==2;
        zone.setEnabled(area.currentIndex()!=1);
        if(!zone.isEnabled())zone.setCurrentIndex(0);
        if(local&&!zone.currentIndex())zone.setCurrentIndex(1);
        for(auto s:{&x,&y,&w,&h})s->setEnabled(local);
        if(local){
            auto t=report["grids"].toArray().at(zone.currentIndex()-1).toObject();
            int cols=t["width"].toInt(),rows=t["height"].toInt();
            x.setMaximum(cols);y.setMaximum(rows);w.setMaximum(cols);h.setMaximum(rows);
            w.setValue(512);h.setValue(512);
            x.setValue((cols-w.value())/2+1);y.setValue((rows-h.value())/2+1);
        }
    };
    QObject::connect(&area,&QComboBox::currentTextChanged,&d,reset);
    QObject::connect(&zone,&QComboBox::currentTextChanged,&d,reset);reset();
    form.addRow(new QLabel("输出为线性功率 GeoTIFF、有效掩膜和质量报告。\n默认仅几何校正。局部窗口使用目标格网行列。"));
    QPushButton go("选择输出目录并执行");form.addRow(&go);
    QObject::connect(&go,&QPushButton::clicked,&d,&QDialog::accept);
    if(!d.exec())return;
    Warp job;job.input=request;job.threads=threads.value();job.bilinear=method.currentIndex()==0;
    job.rtc=rtc.isChecked();job.globalRtc=job.rtc&&global.isChecked();job.mesh=job.globalRtc&&mesh.isChecked();job.dual=dual.isChecked();job.predict=predict.isChecked();
    job.zone=zone.currentData().toInt();job.strict=area.currentIndex()==1;
    if(area.currentIndex()==2)job.window=QRect(x.value()-1,y.value()-1,w.value(),h.value());
    job.folder=QFileDialog::getExistingDirectory(parent,"选择地形校正输出目录");
    if(job.folder.isEmpty())return;
    BusyDialog busy(parent);busy.setWindowTitle("地形校正 · 检查输入与分块处理");
    QVBoxLayout box(&busy);QProgressBar bar;bar.setMinimumWidth(400);box.addWidget(&bar);
    QPushButton cancel("取消");box.addWidget(&cancel);
    QObject::connect(&cancel,&QPushButton::clicked,&busy,&BusyDialog::reject);
    QElapsedTimer elapsed;elapsed.start();
    QTimer timer;QObject::connect(&timer,&QTimer::timeout,&busy,[&]{
        int pc=busy.progress.percent.load();
        if(pc>0&&!busy.progress.cancel)busy.setWindowTitle(QString("RD %1% · 预计剩余 %2 秒").arg(pc).arg(elapsed.elapsed()*(100-pc)/pc/1000));
        bar.setValue(pc);cancel.setEnabled(!busy.progress.cancel);
    });timer.start(150);
    QString error;QFutureWatcher<QString> watcher;
    QObject::connect(&watcher,&QFutureWatcher<QString>::finished,&busy,&QDialog::accept);
    watcher.setFuture(QtConcurrent::run([&]()->QString{
        try{return execute(job,busy.progress);}
        catch(const std::exception& e){error=QString::fromUtf8(e.what());}
        catch(...){error="地形校正发生未知异常";}return {};
    }));
    if(!busy.exec())busy.progress.cancel=true;
    watcher.waitForFinished();
    auto folder=watcher.result();
    if(folder.isEmpty()){
        if(!busy.progress.cancel)QMessageBox::warning(parent,"地形校正失败",error);
        return;
    }
    if(QMessageBox::question(parent,"地形校正完成","成果已保存到 "+folder+"\n请通过“打开 QSAR 产品”加载 terrain_corrected.qsar。打开输出目录？")==QMessageBox::Yes)
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}
}
