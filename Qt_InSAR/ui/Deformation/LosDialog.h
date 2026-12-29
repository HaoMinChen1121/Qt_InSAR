#pragma once
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include "algorithms/Los.h"
#include <QDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QSpinBox>
#include <QSettings>
#include <QStandardPaths>
#include <QLabel>
#include <QLineEdit>
#include <QCheckBox>
#include <QPushButton>
#include <QFileDialog>
#include <QPainter>
#include <QMouseEvent>
#include <QMessageBox>
#include <QProgressDialog>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <atomic>
namespace los {
class ReferenceView:public QWidget {
    QImage image;QPoint start;
    QPoint pixel(QPoint p)const{
        return {qBound(0,int((p.x()+.5)*nx/width()),nx-1),qBound(0,int((p.y()+.5)*ny/height()),ny-1)};
    }
public:
    int nx,ny;
    QRect roi;
    std::function<void(QRect)> select;
    explicit ReferenceView(Raster& r):nx(r.w),ny(r.h){
        setFixedSize(QSize(nx,ny).scaled(540,470,Qt::KeepAspectRatio));
        setCursor(Qt::CrossCursor);
        V values(width()*height()),valid;
        ensure(r.ds->GetRasterBand(1)->RasterIO(GF_Read,0,0,nx,ny,values.data(),width(),height(),GDT_Float64,0,0)==CE_None,"Preview failed");
        auto good=[&](double x){return std::isfinite(x)&&x!=-9999&&(!r.has||x!=r.nd);};
        for(double v:values)if(good(v))valid.push_back(v);
        double lo=quantile(valid,.02),hi=quantile(valid,.98);
        image=QImage(size(),QImage::Format_RGB32);
        for(int i=0;i<int(values.size());++i){
            double v=values[i];int g=good(v)?int(qBound(0.,(v-lo)/std::max(hi-lo,1e-9),1.)*220)+20:0;
            image.setPixel(i%width(),i/width(),good(v)?qRgb(g,g,g):qRgb(30,46,61));
        }
    }
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);p.drawImage(0,0,image);
        if(roi.isEmpty())return;
        p.setPen(QPen(QColor("#ffb020"),2));
        QRectF a(roi.x()*double(width())/nx,roi.y()*double(height())/ny,roi.width()*double(width())/nx,roi.height()*double(height())/ny);
        if(a.width()<4&&a.height()<4)p.drawEllipse(a.center(),5.,5.);
        else p.drawRect(a);
    }
    void mousePressEvent(QMouseEvent* e) override{
        if(e->button()==Qt::LeftButton){start=pixel(e->pos());select(QRect(start,start));}
    }
    void mouseMoveEvent(QMouseEvent* e) override{
        if(e->buttons()&Qt::LeftButton){
            auto b=pixel(e->pos());
            select(QRect(QPoint(qMin(start.x(),b.x()),qMin(start.y(),b.y())),QPoint(qMax(start.x(),b.x()),qMax(start.y(),b.y()))));
        }
    }
};
inline QString dialog(QWidget* parent){
    Options o;
    QSettings recent(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","LOS");
    o.input=QFileDialog::getOpenFileName(parent,"计算 LOS 位移 · 选择地理编码解缠相位",recent.value("phaseDir",QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString(),"地理编码 (geocoded.qsar)");
    if(o.input.isEmpty())return {};
    if(stage::read(o.input)["productType"]=="LOSDisplacement")
        throw std::runtime_error("这是已有的 LOS 成果，请点击「打开 LOS 成果」。");
    auto file=band(o.input,"unw_phase");
    ensure(!file.isEmpty(),"请选择含解缠相位的 geocoded.qsar");
    recent.setValue("phaseDir",QFileInfo(o.input).absolutePath());
    Raster phase(file);
    QDialog d(parent);d.setWindowTitle("LOS 相对位移  |  正值朝向卫星  ·  mm");
    auto layout=new QHBoxLayout(&d);
    auto view=new ReferenceView(phase);layout->addWidget(view);
    auto form=new QFormLayout;layout->addLayout(form);
    auto note=new QLabel("单击选择参考点，拖动选择矩形。\n仅保留参考连通域，按区域中位数归零。");
    form->addRow(note);
    auto line=new QHBoxLayout;
    QSpinBox x,y,w,h;
    for(auto s:{&x,&y,&w,&h}){
        s->setRange(1,(s==&x||s==&w)?phase.w:phase.h);line->addWidget(s);
    }
    form->addRow("列 / 行 / 宽 / 高",line);
    auto sync=[&]{
        view->roi=QRect(x.value()-1,y.value()-1,w.value(),h.value());view->update();
    };
    view->select=[&](QRect a){x.setValue(a.x()+1);y.setValue(a.y()+1);w.setValue(a.width());h.setValue(a.height());sync();};
    for(auto s:{&x,&y,&w,&h})QObject::connect(s,qOverload<int>(&QSpinBox::valueChanged),&d,sync);
    QSpinBox grade;grade.setRange(2,5);form->addRow("最低可靠等级", &grade);
    QDoubleSpinBox limit;limit.setRange(0,100000);limit.setSpecialValueText("自动 · P2 / P98");form->addRow("对称色限 ± mm",&limit);
    o.obs=observation(o.input);
    QLineEdit m(o.obs["masterTime"].toString()),s(o.obs["slaveTime"].toString());
    QLineEdit wave;
    if(o.obs["wavelengthM"].toDouble()>0)wave.setText(QString::number(o.obs["wavelengthM"].toDouble(),'g',15));
    form->addRow("主影像 UTC", &m);form->addRow("辅影像 UTC",&s);form->addRow("波长 (m)",&wave);
    bool known=o.obs.contains("order");
    if(known)ensure(o.obs["flatEarthRemoved"].toBool()&&o.obs["topographicPhaseRemoved"].toBool()&&o.obs["order"]=="master*conj(slave)","不支持当前相位约定或尚未去平地、去地形");
    for(auto edit:{&m,&s,&wave})edit->setReadOnly(known&&!edit->text().isEmpty());
    m.setPlaceholderText("YYYY-MM-DD 或 ISO UTC");s.setPlaceholderText(m.placeholderText());
    QCheckBox confirm("已核实主 × 共轭辅、弧度、去平地与去地形");
    confirm.setChecked(known);form->addRow(&confirm);
    QLineEdit ap,ad,out(QFileInfo(o.input).absolutePath());
    auto path=[&](QLineEdit* field,QString name,bool directory){
        auto box=new QHBoxLayout;box->addWidget(field);
        auto pick=new QPushButton("…");pick->setFixedWidth(32);box->addWidget(pick);
        QObject::connect(pick,&QPushButton::clicked,&d,[&,field,directory,name]{
            auto p=directory?QFileDialog::getExistingDirectory(&d,name,field->text()):QFileDialog::getOpenFileName(&d,name,{},"GeoTIFF (*.tif)");
            if(!p.isEmpty())field->setText(p);
        });
        form->addRow(name,box);
    };
    form->addRow(new QLabel("可选对照 · 同一影像对、极化和网格，ASF 两项同时提供"));
    path(&ap,"ASF 解缠 (rad)",false);path(&ad,"ASF LOS (m)",false);path(&out,"输出目录",true);
    form->addRow(new QLabel("未校正大气与残余斜坡。单点参考请谨慎使用。"));
    QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    buttons.button(QDialogButtonBox::Ok)->setText("计算 LOS");
    form->addRow(&buttons);
    QObject::connect(&buttons,&QDialogButtonBox::accepted,&d,&QDialog::accept);
    QObject::connect(&buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    while(d.exec()){
        try{
            ensure(confirm.isChecked(),"请确认相位物理约定");
            o.roi=view->roi;o.grade=grade.value();o.limit=limit.value();o.output=out.text().trimmed();
            o.asfPhase=ap.text();o.asfLos=ad.text();
            ensure(!o.output.isEmpty()&&o.roi.isValid(),"请选择参考点或矩形，并指定输出目录");
            o.obs["masterTime"]=m.text().trimmed();o.obs["slaveTime"]=s.text().trimmed();
            o.obs["wavelengthM"]=wave.text().toDouble();
            if(!known||!wave.isReadOnly()||!m.isReadOnly()||!s.isReadOnly())o.obs["origin"]="manual confirmation";
            o.obs["order"]="master*conj(slave)";o.obs["flatEarthRemoved"]=true;o.obs["topographicPhaseRemoved"]=true;
            factor(o.obs);
            QProgressDialog progress("正在计算 LOS 与质量统计…","取消",0,100,parent);
            progress.setAutoClose(false);progress.setAutoReset(false);
            std::atomic<bool> stop{false};
            QFutureWatcher<QString> watcher;
            QString error;
            QObject::connect(&progress,&QProgressDialog::canceled,&progress,[&]{stop=true;});
            QObject::connect(&watcher,&QFutureWatcher<QString>::finished,&progress,&QDialog::accept);
            watcher.setFuture(QtConcurrent::run([&]()->QString{
                try{
                    int prev=-1;
                    return run(o,[&](int percent){
                        if(prev!=percent)QMetaObject::invokeMethod(&progress,"setValue",Qt::QueuedConnection,Q_ARG(int,percent));
                        prev=percent;return !stop.load();
                    });
                }catch(const std::exception& e){error=QString::fromUtf8(e.what());return {};}
            }));
            progress.exec();watcher.waitForFinished();
            if(!stop.load())ensure(error.isEmpty(),error);
            return watcher.result();
        }catch(const std::exception& e){QMessageBox::warning(parent,"LOS",QString::fromUtf8(e.what()));}
    }
    return {};
}
}
