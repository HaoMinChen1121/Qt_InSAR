#pragma once
#include "ui/Map/SarWorkbench.h"
#include <qgsrubberband.h>
#include <qgsmapcanvas.h>
#include <qgsproject.h>
#include <qgscoordinatetransform.h>
#include <QPointer>
namespace sar74 {
class MapMarks : public QObject {
    QPointer<QgsMapCanvas> canvas;
    QVector<QPointer<QgsRubberBand>> bands;
    Workbench* work;
    void clear(){for(auto b:bands)if(b)delete b.data();bands.clear();}
public:
    MapMarks(QgsMapCanvas* c,Workbench* w):QObject(w),canvas(c),work(w){
        connect(c,&QgsMapCanvas::destinationCrsChanged,this,[this]{refresh();});
    }
    ~MapMarks()override{clear();}
    void refresh(){
        clear();if(!canvas)return;
        auto list=work->visibleMarks();if(list.isEmpty())return;
        try{
            auto ds=mapio::open(work->gridPath());double g[6];mapio::grid(ds.get(),g);
            auto src=QgsCoordinateReferenceSystem::fromWkt(QString::fromUtf8(ds->GetProjectionRef()));
            auto dst=canvas->mapSettings().destinationCrs();
            if(!src.isValid()||!dst.isValid())return;
            QgsCoordinateTransform transform(src,dst,QgsProject::instance()->transformContext());
            for(auto &m:list){
                if(!m.visible)continue;
                QgsPolylineXY pts;
                auto add=[&](double x,double y){pts<<transform.transform(QgsPointXY(g[0]+x*g[1],g[3]+y*g[5]));};
                if(m.area){
                    auto r=m.bounds();double x=r.x(),y=r.y(),u=r.right()+1.,v=r.bottom()+1.;
                    add(x,y);add(u,y);add(u,v);add(x,v);add(x,y);
                }else for(auto p:m.points)add(p.x()+.5,p.y()+.5);
                auto geom=m.area?QgsGeometry::fromPolygonXY({pts}):QgsGeometry::fromPolylineXY(pts);
                auto band=new QgsRubberBand(canvas.data(),m.area?Qgis::GeometryType::Polygon:Qgis::GeometryType::Line);
                bands.append(QPointer<QgsRubberBand>(band));
                band->setStrokeColor(m.color);auto fill=m.color;fill.setAlpha(30);band->setFillColor(fill);
                band->setWidth(2);band->setToGeometry(geom,dst);band->show();
            }
        }catch(...){clear();qWarning("SAR map annotation transform failed");}
    }
};
}
