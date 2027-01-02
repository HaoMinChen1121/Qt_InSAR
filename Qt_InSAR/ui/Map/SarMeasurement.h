#pragma once
#include "ui/Radar/RadarPreview.h"
#include <QDialog>
#include <QComboBox>
#include <QMessageBox>
#include <QDoubleSpinBox>

namespace sarMeasurement {
inline QString audit(QJsonObject a,const QJsonArray& rows){
    auto key=a["key"].toString().split('/');
    if(key.size()!=3)return "缺少波段注释";
    QString pol=key[1];
    QString peer=pol=="VV"?"VH":pol=="VH"?"VV":pol=="HH"?"HV":pol=="HV"?"HH":"";
    QJsonObject b;
    for(auto item:rows){
        auto row=item.toObject();
        if(row["key"].toString().section('/',0,1)==key[0]+"/"+peer){
            if(!b.isEmpty())return "配对波段不唯一";
            b=row;
        }
    }
    if(b.isEmpty())return "无同条带配对波段";
    for(QString k:{"mission","orbit","type","projection","start","stop"}){
        if(a[k].toString().isEmpty()||b[k].toString().isEmpty())return "缺少 "+k;
        if(a[k]!=b[k])return "不一致 · "+k;
    }
    for(QString k:{"width","height","rangeSpacing","azSpacing","intervalSeconds","nearSeconds","samplingHz"}){
        double x=a[k].toDouble(),y=b[k].toDouble();
        if(!(x>0&&y>0))return "缺少 "+k;
        if(std::abs(x-y)>1e-10*std::max(x,y))return "不一致 · "+k;
    }
    if(a["type"]=="SLC"){
        if(!a["bursts"].toInt()||a["burstTimesUs"].toArray().size()!=a["bursts"].toInt())return "缺少 Burst 时序";
        for(QString k:{"bursts","linesPerBurst","samplesPerBurst","burstTimesUs"})
            if(a[k]!=b[k])return "不一致 · "+k;
    }
    return pol+" / "+peer+" · 注释参数一致";
}
inline void browse(QWidget* parent,QJsonObject row){
    auto path=row["measurementPath"].toString();
    auto ds=radarPreview::read(path);
    bool slc=row["type"]=="SLC";
    if(!ds||ds->GetRasterCount()!=1||ds->GetRasterXSize()!=row["width"].toInt()||
       ds->GetRasterYSize()!=row["height"].toInt()||
       (slc?!GDALDataTypeIsComplex(ds->GetRasterBand(1)->GetRasterDataType()):
            ds->GetRasterBand(1)->GetRasterDataType()!=GDT_UInt16)){
        QMessageBox::warning(parent,"雷达浏览","请检查 measurement 文件、尺寸和类型\n"+path);return;
    }
    auto axes=sarDisplay::Orientation::from(ds.get());
    ds.reset();
    auto dlg=new QDialog(parent,Qt::Window);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(row["key"].toString()+(slc?" · SLC 幅度":" · GRD DN")+" · 源像元浏览");
    auto layout=new QVBoxLayout(dlg);
    auto bar=new QHBoxLayout;layout->addLayout(bar);
    auto direction=new QComboBox;direction->addItems({"原始方向",axes.known?"北向近似":"北向未知"});
    direction->setEnabled(axes.known);bar->addWidget(direction);
    auto fit=new QPushButton("全景"),one=new QPushButton("1:1");
    bar->addWidget(fit);bar->addWidget(one);
    bar->addWidget(new QLabel("显示拉伸 20 log₁₀(A)"));
    auto lo=new QDoubleSpinBox,hi=new QDoubleSpinBox;
    for(auto spin:{lo,hi}){spin->setRange(-100,160);bar->addWidget(spin);}
    lo->setValue(10);hi->setValue(55);
    auto apply=new QPushButton("应用");bar->addWidget(apply);bar->addStretch();
    auto status=new QLabel;
    auto view=new radarPreview::View(status,nullptr);
    layout->addWidget(view,1);layout->addWidget(status);
    QObject::connect(direction,QOverload<int>::of(&QComboBox::currentIndexChanged),view,
        [view,axes](int n){view->orient(n?axes:sarDisplay::Orientation{});});
    QObject::connect(fit,&QPushButton::clicked,view,[view]{view->fit();});
    QObject::connect(one,&QPushButton::clicked,view,[view]{view->one();});
    QObject::connect(apply,&QPushButton::clicked,view,[=]{
        if(lo->value()>=hi->value()){status->setText("上限必须大于下限");return;}
        auto& s=view->recipe;s.measurement=true;s.complexInput=slc;s.a.path=path;
        s.a.low=lo->value();s.a.high=hi->value();
        view->powerStyle(true,true,s.a.low,s.a.high);view->load(path);
    });
    dlg->resize(1120,760);dlg->show();apply->click();
}
}
