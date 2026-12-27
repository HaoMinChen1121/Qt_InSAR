#pragma once
#include "algorithms/LosProfile.h"
#include <QPainter>
#include <QMouseEvent>
#include <QWidget>
#include <QPainterPath>
namespace losprobe {
class Plot:public QWidget{
public:
    Profile data;
    int current=-1;
    std::function<void(int)> locate;
    Plot(){setMinimumSize(590,224);setMouseTracking(true);}
    void draw(QPainter& p,int w,int h){
        p.fillRect(0,0,w,h,QColor("#fcfdff"));p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#233954"));
        if(data.samples.isEmpty()){p.drawText(rect(),Qt::AlignCenter,"在地图左击添加顶点，右击完成。也可以选取两个已有点位。");return;}
        const auto& rows=data.samples;
        double length=rows.last().distance;
        auto x=[&](double d){return 75+(w-100)*d/length;};
        QColor blue("#196cc0"),orange("#d95b12"),green("#008278"),purple("#8455a7");
        p.drawText(10,18,data.name+"   "+data.methodName()+QString("   Δ %1 m   宽 %2 m").arg(data.step).arg(data.width));
        bool pair=false;for(auto& s:rows)if(s.paired){pair=true;break;}
        int panels=1+int(pair)+int(!data.dem.isEmpty());
        int height=(h-53)/panels;
        using Field=double Station::*;
        auto panel=[&](int k,Field field,Field second,QString unit,QColor color){
            double lo=1e300,hi=-1e300;
            for(auto& s:rows)for(auto f:{field,second})if(f&&std::isfinite(s.*f)){lo=qMin(lo,s.*f);hi=qMax(hi,s.*f);}
            if(lo>hi)return;
            double pad=qMax(.001,(hi-lo)*.1);lo-=pad;hi+=pad;
            int top=30+k*height;
            auto y=[&](double v){return top+(hi-v)/(hi-lo)*(height-12);};
            for(int j=0;j<3;j++){
                double v=lo+j*(hi-lo)*.5;
                p.setPen(QColor("#dce3ec"));p.drawLine(QPointF(75,y(v)),QPointF(w-25,y(v)));
                p.setPen(QColor("#43546a"));p.drawText(QRectF(0,y(v)-9,69,18),Qt::AlignRight|Qt::AlignVCenter,QString::number(v,'f',2));
            }
            if(lo<0&&hi>0){p.setPen(QPen(QColor("#95a6bc"),1,Qt::DashLine));p.drawLine(QPointF(75,y(0)),QPointF(w-25,y(0)));}
            for(auto f:{field,second})if(f){
                QPainterPath line;bool start=true;
                p.setPen(QPen(f==field?color:orange,1.6,f==field?Qt::SolidLine:Qt::DashLine));
                for(auto& s:rows){
                    if(!std::isfinite(s.*f)){start=true;continue;}
                    QPointF pt(x(s.distance),y(s.*f));if(start){line.moveTo(pt);p.drawPoint(pt);}else line.lineTo(pt);start=false;
                }
                p.drawPath(line);
            }
            p.setPen(color);p.drawText(80,top+12,unit);
            if(second){p.setPen(orange);p.drawText(252,top+12,"┄ 推算 ASF (mm)");}
        };
        panel(0,pair?&Station::common:&Station::local,pair?&Station::asf:nullptr,pair?"配对本地 (mm)":"本地 LOS (mm)",blue);
        if(pair)panel(1,&Station::delta,nullptr,"本地 − ASF (mm)",green);
        if(!data.dem.isEmpty())panel(panels-1,&Station::elevation,nullptr,"DEM (m)",purple);
        p.setPen(QColor("#43546a"));
        for(int i=0;i<=5;i++)p.drawText(QRectF(x(length*i/5)-32,h-26,64,20),Qt::AlignCenter,QString::number(length*i/5000,'f',2));
        p.drawText(w-104,18,"距离 (km)");
        if(current>=0&&current<rows.size()){
            int xx=qRound(x(rows[current].distance));p.setPen(QPen(QColor("#3e5166"),1,Qt::DotLine));p.drawLine(xx,25,xx,h-29);
        }
    }
    void paintEvent(QPaintEvent*)override{QPainter p(this);draw(p,width(),height());}
    void mouseMoveEvent(QMouseEvent* e)override{
        if(data.samples.isEmpty()||!locate)return;
        auto d=qBound(0.,(e->pos().x()-75.)/(width()-100),1.)*data.samples.last().distance;
        int i=qMin(data.samples.size()-1,int(d/data.step));
        if(i+1<data.samples.size()&&d-data.samples[i].distance>data.samples[i+1].distance-d)++i;
        locate(i);
    }
};
}
