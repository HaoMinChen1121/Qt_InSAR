#pragma once
#include <QAction>
#include <QToolButton>
#include <QJsonObject>
#include <QJsonArray>
#include <cmath>

namespace spatial {
inline QToolButton* statusControl(QWidget* parent,QAction* action){
    auto b=new QToolButton(parent);
    b->setAutoRaise(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setToolTip(action->text());
    b->setAccessibleName(action->text());
    QObject::connect(b,&QToolButton::clicked,action,&QAction::trigger);
    return b;
}
// Use the published report only. View CRS and output CRS have independent lifetimes.
inline QStringList outputRows(const QJsonObject& report){
    auto epsg=report["targetEPSG"].toInt();
    auto gt=report["geoTransform"].toArray();
    auto w=report["width"].toInt(),h=report["height"].toInt();
    QString spacing="未记录";
    if(gt.size()==6){
        bool valid=true;
        for(auto v:gt)valid=valid&&v.isDouble();
        if(valid)spacing=QString("%1 × %2（%3）")
            .arg(std::hypot(gt.at(1).toDouble(),gt.at(4).toDouble()),0,'g',9)
            .arg(std::hypot(gt.at(2).toDouble(),gt.at(5).toDouble()),0,'g',9)
            .arg(epsg==4326?"度":(epsg>=32601&&epsg<=32660)||(epsg>=32701&&epsg<=32760)||epsg==3857?"米":"CRS 单位");
    }
    return {QString("输出 CRS  ")+(epsg>0?QString("EPSG:%1").arg(epsg):QString("未记录 EPSG")),
        QString("格网  ")+(w>0&&h>0?QString("%1 × %2").arg(w).arg(h):QString("未记录")),
        QString("间距  ")+spacing};
}
}
