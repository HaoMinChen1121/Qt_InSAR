#pragma once
#include "ui/Map/SarPlots.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <functional>
namespace sar74 {
struct Mark {
    QString name;
    QColor color;
    bool area=false,visible=true;
    QVector<QPoint> points;
    QRect bounds()const{
        auto a=points.first(),b=points.last();
        return QRect(std::min(a.x(),b.x()),std::min(a.y(),b.y()),std::abs(a.x()-b.x())+1,std::abs(a.y()-b.y())+1);
    }
    QString error()const{
        if(points.size()<2||points.size()>4096||name.isEmpty()||!color.isValid())return "对象参数无效";
        if(area){
            auto r=bounds();
            if(points.size()!=2||qint64(r.width())*r.height()>4000000)return "ROI 上限 400 万像元";
        }else{
            qint64 n=1;
            for(int i=1;i<points.size();++i){
                QPoint d=points[i]-points[i-1];
                if(d.isNull())return "相邻节点不能重合";
                n+=std::max(std::abs(d.x()),std::abs(d.y()));
            }
            if(n>200000)return "剖面上限 20 万点";
        }
        return {};
    }
    QJsonObject json()const{
        QJsonArray a;for(auto p:points)a.append(QJsonArray{p.x(),p.y()});
        return {{"name",name},{"color",color.name()},{"area",area},{"visible",visible},{"points",a}};
    }
    static Mark parse(QJsonObject o,QSize size){
        Mark m{o["name"].toString(),QColor(o["color"].toString()),o["area"].toBool(),o["visible"].toBool(true),{}};
        for(auto v:o["points"].toArray()){
            auto pair=v.toArray();if(pair.size()!=2)return {};
            QPoint p(pair.at(0).toInt(-1),pair.at(1).toInt(-1));
            if(!QRect(QPoint(),size).contains(p))return {};
            m.points<<p;
        }
        return m.error().isEmpty()?m:Mark{};
    }
};
struct Trace {
    QString name;
    QVector<QPoint> pixels;
    QVector<double> distances;
    Series data;
    QString error;
};
class LinkedPlot: public Plot {
public:
    QVector<Trace> traces;
    QStringList bands;
    int active=0;
    bool difference=false,db=true;
    std::function<void(QPoint)> locate;
    explicit LinkedPlot(QWidget* parent):Plot(parent){setMouseTracking(true);setMinimumSize(300,150);}
    void refresh(){
        values.clear();x0=0;x1=0;y0=INFINITY;y1=-INFINITY;
        for(auto &t:traces){
            x1=std::max(x1,t.distances.last());
            if(difference){
                QVector<double> delta;
                for(int j=0;j<t.pixels.size();++j)delta<<t.data[1][j]-t.data[0][j];
                values<<delta;
            }else values+=t.data;
        }
        for(auto &row:values)for(double v:row)if(std::isfinite(v)){y0=std::min(y0,v);y1=std::max(y1,v);}
        if(!std::isfinite(y0)){y0=-1;y1=1;}
        double margin=std::max(1e-8,(y1-y0)*.05);
        y0-=margin;y1+=margin;
        xLabel="累计距离 (m)";yLabel=QString(difference?"B − A":"功率")+(db?" (dB)":" (线性)");
        distances.clear();
        for(auto &t:traces)for(int i=0;i<(difference?1:t.data.size());++i)distances<<t.distances;
        cursor=-1;update();
    }
    void mouseMoveEvent(QMouseEvent* e)override{
        if(active<0||active>=traces.size())return;
        auto &t=traces[active];double x=(e->pos().x()-90.)/(width()-145)*x1;
        if(x<0||x>t.distances.last())return;
        int j=int(std::lower_bound(t.distances.cbegin(),t.distances.cend(),x)-t.distances.cbegin());
        if(j>0&&x-t.distances[j-1]<t.distances[j]-x)--j;
        cursor=t.distances[j];update();if(locate)locate(t.pixels[j]);
    }
    void nearest(QPoint p){
        if(active<0||active>=traces.size())return;
        auto &t=traces[active];double best=INFINITY;
        for(int i=0;i<t.pixels.size();++i){
            auto d=t.pixels[i]-p;double v=double(d.x())*d.x()+double(d.y())*d.y();
            if(v<best){best=v;cursor=t.distances[i];}
        }
        update();
    }
};
}
