#pragma once
#include "services/grd/GrdProcess.h"
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QPushButton>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPainter>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
namespace grd {
inline void preview(QWidget* parent,QString path){
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly))return;
    auto root=QJsonDocument::fromJson(f.readAll()).object();
    if(root["productType"]!="GRDBackscatter"){QMessageBox::warning(parent,"GRD","请选择 calibrated.qsar");return;}
    QDialog d(parent);d.setWindowTitle("GRD 后向散射 · 原始地距格网（未地形校正）");
    QVBoxLayout box(&d);QComboBox band,mode;QLabel image,hist,summary;
    summary.setTextFormat(Qt::PlainText);summary.setWordWrap(true);image.setAlignment(Qt::AlignCenter);
    image.setFixedSize(640,390);
    auto dir=QFileInfo(path).dir();
    for(auto item:root["bands"].toArray()){
        auto row=item.toObject();auto file=row["file"].toString();
        if(row["unit"]=="1"&&file==QFileInfo(file).fileName()&&file.endsWith(".tif"))band.addItem(file,row);
    }
    if(!band.count()){QMessageBox::warning(parent,"GRD","缺少线性功率波段");return;}
    mode.addItems({"dB","线性功率"});
    QHBoxLayout controls;controls.addWidget(&band,1);controls.addWidget(&mode);box.addLayout(&controls);
    box.addWidget(&image);box.addWidget(&hist);box.addWidget(&summary);
    QString cached;std::vector<float> px;int w=0,h=0;
    auto update=[&]{
        auto row=band.currentData().toJsonObject(),s=row["stats"].toObject();
        if(cached!=row["file"].toString()){
        cached.clear();
        Dataset ds((GDALDataset*)GDALOpen(dir.filePath(row["file"].toString()).toUtf8(),GA_ReadOnly),GDALClose);
        hist.clear();summary.clear();image.setText("无法读取栅格");
        if(!ds||!ds->GetRasterCount())return;
        auto size=QSize(ds->GetRasterXSize(),ds->GetRasterYSize()).scaled(image.size(),Qt::KeepAspectRatio);
        w=size.width();h=size.height();if(!w||!h)return;
        px.resize(w*h);
        if(ds->GetRasterBand(1)->RasterIO(GF_Read,0,0,ds->GetRasterXSize(),ds->GetRasterYSize(),px.data(),w,h,GDT_Float32,0,0)!=CE_None)return;
        cached=row["file"].toString();
        }
        double l=s["dbP02Approx"].toDouble(),r=s["dbP98Approx"].toDouble();
        if(r<=l)r=l+0.1;
        bool db=mode.currentIndex()==0;
        double low=db?l:std::pow(10.,l/10),high=db?r:std::pow(10.,r/10);
        QImage frame(w,h,QImage::Format_RGB32);
        for(int i=0;i<w*h;++i){
            double p=px[i];if(!(p>0&&std::isfinite(p))){frame.setPixel(i%w,i/w,qRgb(38,54,65));continue;}
            double value=db?10*std::log10(p):p;
            int g=int(255*qBound(0.,(value-low)/(high-low),1.));
            frame.setPixel(i%w,i/w,qRgb(g,g,g));
        }
        image.setPixmap(QPixmap::fromImage(frame));
        auto bins=s["dbHistogram"].toArray();QPixmap chart(640,65);chart.fill(QColor("#eef4f8"));
        QPainter painter(&chart);painter.setPen(QColor("#166586"));
        double peak=1;for(auto n:bins)peak=std::max(peak,n.toDouble());
        for(int i=0;i<bins.size();++i){int x=i*640/bins.size();painter.drawLine(x,64,x,64-int(62*bins[i].toDouble()/peak));}
        painter.end();hist.setPixmap(chart);
        if(db)s=row["dbStats"].toObject();
        summary.setText(QString("功率直方图（dB）  −90 至 +30   ·   当前拉伸 %1 至 %2 %3\n%3 统计   有效 %4   最小 %5   最大 %6   均值 %7   标准差 %8")
            .arg(low).arg(high).arg(mode.currentText()).arg(s["valid"].toDouble(),0,'f',0)
            .arg(s["min"].toDouble()).arg(s["max"].toDouble()).arg(s["mean"].toDouble()).arg(s["stddev"].toDouble()));
    };
    QObject::connect(&mode,&QComboBox::currentTextChanged,&d,update);
    QObject::connect(&band,&QComboBox::currentTextChanged,&d,update);
    update();d.exec();
}
inline void run(QWidget* parent){
    auto path=QFileDialog::getOpenFileName(parent,"选择 Sentinel-1 GRD ZIP 或 SAFE 内的 manifest.safe",{},"Sentinel-1 (*.zip manifest.safe)");
    if(path.isEmpty())return;
    QDialog d(parent);d.setWindowTitle("GRD 辐射定标");QFormLayout form(&d);
    QLabel input(QFileInfo(path).fileName());input.setTextFormat(Qt::PlainText);input.setWordWrap(true);form.addRow("输入",&input);
    QCheckBox vv("VV"),vh("VH"),hh("HH"),hv("HV"),sigma("Sigma⁰"),beta("Beta⁰"),gamma("Gamma⁰"),thermal("去除热噪声（已改正时跳过）"),db("另存 dB 波段");
    vv.setChecked(true);sigma.setChecked(true);thermal.setChecked(true);
    auto group=[&](QString label,QList<QCheckBox*> list){
        auto layout=new QHBoxLayout;for(auto c:list)layout->addWidget(c);form.addRow(label,layout);
    };
    group("极化",{&vv,&vh,&hh,&hv});group("输出系数",{&sigma,&beta,&gamma});
    form.addRow(&thermal);form.addRow(&db);
    QSpinBox threshold;threshold.setRange(0,65535);threshold.setSpecialValueText("关闭");form.addRow("左右边界连续低值阈值 DN",&threshold);
    form.addRow(new QLabel("默认剔除零值及无效功率。边界阈值为实验选项，可能误删水体。\n输出保留地距格网。Gamma⁰ 为 LUT 定标值，未做地形平坦化。"));
    QPushButton go("选择输出目录并开始");form.addRow(&go);
    QObject::connect(&go,&QPushButton::clicked,&d,&QDialog::accept);
    if(!d.exec())return;
    Job j;j.source=path;j.db=db.isChecked();j.thermal=thermal.isChecked();j.edgeDN=threshold.value();
    for(auto c:{&vv,&vh,&hh,&hv})if(c->isChecked())j.polarizations<<c->text();
    if(sigma.isChecked())j.keys<<"sigmaNought";
    if(beta.isChecked())j.keys<<"betaNought";
    if(gamma.isChecked())j.keys<<"gamma";
    j.folder=QFileDialog::getExistingDirectory(parent,"选择输出目录");if(j.folder.isEmpty())return;
    QDialog busy(parent);busy.setWindowTitle("正在核查与定标");QVBoxLayout layout(&busy);
    QProgressBar bar;bar.setMinimumWidth(360);QPushButton stop("取消");layout.addWidget(&bar);layout.addWidget(&stop);
    Progress p;QTimer timer;QFutureWatcher<QString> watcher;QString error;
    QObject::connect(&timer,&QTimer::timeout,&busy,[&]{bar.setValue(p.percent.load());});timer.start(150);
    QObject::connect(&stop,&QPushButton::clicked,&busy,[&]{p.cancel=true;stop.setEnabled(false);stop.setText("正在取消…");});
    QObject::connect(&watcher,&QFutureWatcher<QString>::finished,&busy,&QDialog::accept);
    watcher.setFuture(QtConcurrent::run([&]()->QString{
        try{return process(j,p);}catch(const std::exception& e){error=QString::fromUtf8(e.what());}
        catch(...){error="定标发生未知错误";}return {};
    }));
    if(!busy.exec())p.cancel=true;
    watcher.waitForFinished();
    if(p.cancel&&watcher.result().isEmpty())return;
    if(!error.isEmpty()){QMessageBox::warning(parent,"定标未完成",error);return;}
    QMessageBox::information(parent,"定标完成",watcher.result());preview(parent,watcher.result());
}
}
