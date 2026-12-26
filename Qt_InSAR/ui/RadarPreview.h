#pragma once
#include <QFileInfo>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QComboBox>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QLabel>
#include <QPushButton>
#include <QImage>
#include <QPixmap>
#include <gdal_priv.h>
#include <memory>
#include <vector>
#include <algorithm>
#include <cmath>
#include <functional>
namespace radarPreview {
inline void clear(QTabWidget* parent){
    if(parent->count()>1){
        auto old=parent->widget(1);parent->removeTab(1);old->deleteLater();
    }
}
inline void open(QTabWidget* parent,QStringList paths,std::function<void(QString)> select){
    if(paths.isEmpty())return;
    clear(parent);
    auto dlg=new QWidget(parent);
    parent->addTab(dlg,QObject::tr("雷达 · 距离向 × 方位向（非北向上）"));
    parent->setCurrentWidget(dlg);
    dlg->setWindowTitle(QObject::tr("雷达坐标预览 · 横轴距离向，纵轴方位向（非北向上）"));
    auto layout=new QVBoxLayout(dlg);auto box=new QComboBox;
    for(const auto& path:paths)box->addItem(QFileInfo(path).fileName());
    layout->addWidget(box);auto view=new QGraphicsView;layout->addWidget(view,1);
    auto scene=new QGraphicsScene(view);view->setScene(scene);
    view->setDragMode(QGraphicsView::ScrollHandDrag);
    auto status=new QLabel;layout->addWidget(status);
    auto controls=new QHBoxLayout;layout->addLayout(controls);
    for(auto text:QStringList{"+","−",QObject::tr("全景")}){
        auto button=new QPushButton(text);controls->addWidget(button);
        QObject::connect(button,&QPushButton::clicked,dlg,[view,text](){
            if(text.size()>1)view->fitInView(view->sceneRect(),Qt::KeepAspectRatio);
            else {double s=text=="+"?1.4:1/1.4;view->scale(s,s);}
        });
    }
    auto show=[=](int i){
        if(i<0)return;
        scene->clear();status->setText(QObject::tr("无法读取该波段"));
        auto path=paths.at(i);select(path);
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            (GDALDataset*)GDALOpen(path.toUtf8(),GA_ReadOnly),GDALClose);
        if(!ds||ds->GetRasterCount()!=1)return;
        int w=ds->GetRasterXSize(),h=ds->GetRasterYSize();
        auto band=ds->GetRasterBand(1);
        if(GDALDataTypeIsComplex(band->GetRasterDataType()))return;
        double ratio=std::max(1.,std::max(w,h)/1800.);
        int x=std::max(1,int(w/ratio)),y=std::max(1,int(h/ratio));
        std::vector<float> values(x*y),sorted;
        if(band->RasterIO(GF_Read,0,0,w,h,values.data(),x,y,GDT_Float32,0,0)!=CE_None)return;
        int has=0;float nd=float(band->GetNoDataValue(&has));
        auto valid=[=](float v){return std::isfinite(v)&&(!has||v!=nd);};
        for(float v:values)if(valid(v))sorted.push_back(v);
        if(sorted.empty()){status->setText(QObject::tr("无有效样本"));return;}
        std::sort(sorted.begin(),sorted.end());
        float lo=sorted[sorted.size()/50],hi=sorted[sorted.size()*49/50];
        QImage image(x,y,QImage::Format_ARGB32);
        for(int k=0;k<x*y;k++){
            float v=values[k];int g=valid(v)&&hi>lo?int(240*std::clamp((v-lo)/(hi-lo),0.f,1.f)):120;
            image.setPixel(k%x,k/x,valid(v)?qRgb(g,g,g):qRgba(0,0,0,0));
        }
        scene->addPixmap(QPixmap::fromImage(image));scene->setSceneRect(0,0,x,y);
        view->fitInView(scene->sceneRect(),Qt::KeepAspectRatio);
        status->setText(QObject::tr("%1 × %2 像元   灰度预览 P2–P98   %3 至 %4").arg(w).arg(h).arg(lo).arg(hi));
    };
    QObject::connect(box,QOverload<int>::of(&QComboBox::currentIndexChanged),dlg,show);
    show(0);
    QTimer::singleShot(0,dlg,[view](){view->fitInView(view->sceneRect(),Qt::KeepAspectRatio);});
}
}
