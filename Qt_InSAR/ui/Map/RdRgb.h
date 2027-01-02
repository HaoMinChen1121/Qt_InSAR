#pragma once
#include "ui/Metadata/RdMetadata.h"
#include "renderers/SarDisplayExport.h"
#include <QProgressDialog>
#include <QFileDialog>
#include <QMessageBox>
#include <QFutureWatcher>
#include <QtConcurrentRun>
namespace rdDisplay {
inline QString compose(QWidget* parent){
    auto vv=QFileDialog::getOpenFileName(parent,"选择 RD 的 VV 功率影像",{},"VV (RD_VV_*.tif RD_RTC_EXP_VV_*.tif)");
    if(vv.isEmpty())return {};
    auto vh=QFileDialog::getOpenFileName(parent,"选择同景同分带 VH 功率影像",QFileInfo(vv).dir().absolutePath(),"VH (RD_VH_*.tif RD_RTC_EXP_VH_*.tif)");
    if(vh.isEmpty())return {};
    auto a=read(vv),b=read(vh);
    auto scene=[](QJsonObject o){return o["annotation"].toString().toLower().section('-',4,7);};
    if(a["polarization"]!="VV"||b["polarization"]!="VH"||scene(a).isEmpty()||scene(a)!=scene(b)
       ||a["epsg"]!=b["epsg"]||a["layerType"]!=b["layerType"]){
        QMessageBox::warning(parent,"RD RGB","请选取同景、同分带、同物理量的 VV 和 VH，并保留各自的 QSAR 或质量报告。");
        return {};
    }
    auto dest=QFileDialog::getSaveFileName(parent,"保存 RD 显示影像","RD_RGB_"+QString::number(a["epsg"].toInt())+".tif","GeoTIFF (*.tif)");
    if(dest.isEmpty())return {};
    sarDisplay::Recipe recipe;
    // RD power has intrinsic NoData (-9999), identical to the validity mask.
    recipe.a={vv,{},-25,0};
    recipe.b={vh,{},-32,-5};
    auto stop=std::make_shared<std::atomic_bool>(false);
    QProgressDialog busy("生成 VV、VH、比值 RGB…","取消",0,0,parent);
    busy.setWindowModality(Qt::ApplicationModal);
    QFutureWatcher<QString> task;
    QObject::connect(&busy,&QProgressDialog::canceled,&task,[stop]{stop->store(true);});
    QObject::connect(&task,&QFutureWatcher<QString>::finished,&busy,&QDialog::accept);
    task.setFuture(QtConcurrent::run([recipe,dest,stop]{return sarDisplay::exportRgb(recipe,dest,stop,true);}));
    if(!task.isFinished())busy.exec();
    if(!task.isFinished())stop->store(true);
    auto err=task.result();
    if(err.isEmpty())return dest;
    QMessageBox::warning(parent,"RD RGB",err);
    return {};
}
}
