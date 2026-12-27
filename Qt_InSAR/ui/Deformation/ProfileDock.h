#pragma once
#include "PointDock.h"
#include "ProfilePlot.h"
#include <QDoubleSpinBox>
#include <QProgressDialog>
#include <QSignalBlocker>
#include <QBuffer>
namespace losprobe {
class Profiles:public QDockWidget{
    Dock* points;
    QgsMapCanvas* canvas;
    QgsMapToolEmitPoint* tool;
    QPointer<QgsMapTool> previous;
    QgsRubberBand *line,*marker;
    Plot* plot=new Plot;
    QLabel *summary=new QLabel,*detail=new QLabel;
    QComboBox *method=new QComboBox,*list=new QComboBox;
    QDoubleSpinBox *step=new QDoubleSpinBox,*width=new QDoubleSpinBox;
    QVector<Profile> profiles;
    QgsPolylineXY pending;
    bool drawing=false;
    QString dem;
    int serial=0;
    template<class F> void guard(F f){
        try{f();}catch(const QgsCsException&){detail->setText("坐标转换失败");}
        catch(const std::exception& e){detail->setText(QString::fromUtf8(e.what()));}
    }
    QgsCoordinateTransform transform(QString wkt,bool reverse=false){
        auto a=canvas->mapSettings().destinationCrs(),b=QgsCoordinateReferenceSystem::fromWkt(wkt);
        return QgsCoordinateTransform(reverse?b:a,reverse?a:b,QgsProject::instance());
    }
    QString wkt;
    void locate(int i){
        if(i<0||i>=plot->data.samples.size())return;
        auto s=plot->data.samples.at(i);plot->current=i;plot->update();
        auto pt=transform(wkt,true).transform(s.xy.x(),s.xy.y());
        marker->reset(Qgis::GeometryType::Point);marker->addPoint(pt);marker->show();
        auto fmt=[](double d){return std::isfinite(d)?QString::number(d,'f',3):QString("—");};
        detail->setText(QString("距离 %1 m   行 %2 列 %3   本地 %4   配对本地 %5   推算 ASF %6   差 %7   σ %8 mm   有效 %9/%10   配对 %11   高程 %12 m")
            .arg(fmt(s.distance)).arg(s.row).arg(s.col).arg(fmt(s.local)).arg(fmt(s.common)).arg(fmt(s.asf)).arg(fmt(s.delta)).arg(fmt(s.sd)).arg(s.count).arg(s.total).arg(s.paired).arg(fmt(s.elevation)));
    }
    void showLine(int i){
        pending.clear();drawing=false;line->reset(Qgis::GeometryType::Line);marker->reset(Qgis::GeometryType::Point);
        plot->current=-1;plot->data=profiles.value(i);plot->update();summary->clear();detail->clear();
        if(i<0||i>=profiles.size())return;
        auto& p=profiles[i];wkt=p.projection;
        auto tr=transform(wkt,true);
        for(auto q:p.line)line->addPoint(tr.transform(q.x(),q.y()));
        line->show();
        summary->setText(QString("%1   %2 km   本地有效 %3/%4 (%5%)   本地均值 %6 mm   一次趋势 %7 mm/km   ·   移动曲线光标或单击地图定位")
            .arg(QFileInfo(p.dir).fileName()).arg(p.samples.last().distance/1000,0,'f',3).arg(p.valid).arg(p.samples.size())
            .arg(100.*p.valid/p.samples.size(),0,'f',1).arg(p.mean,0,'f',3).arg(std::isfinite(p.slope)?QString::number(p.slope,'f',5):"—"));
        summary->setToolTip(p.dir+"\n"+p.dem);
    }
    void append(Profile p,Product& product){
        QProgressDialog progress("只读采样…","取消",0,100,this);progress.setWindowModality(Qt::WindowModal);
        p.run(product,[&](int v){progress.setValue(v);return !progress.wasCanceled();});
        p.projection=product.wkt;
        p.name=QString("L%1").arg(++serial,3,10,QChar('0'));
        profiles<<p;QSignalBlocker block(list);list->addItem(p.name);list->setCurrentIndex(profiles.size()-1);showLine(profiles.size()-1);
    }
    void compute(bool usePoints){
        Product prod(points->active());Profile p;
        p.step=step->value();p.method=method->currentIndex();p.width=p.method?width->value():0;p.dem=dem;
        if(usePoints){
            QStringList ids;QVector<QPointF> coords;
            for(auto& m:points->marks)if(m.info["identity"].toString()==prod.identity){
                ids<<m.values[0]+" "+m.values[1];coords<<QPointF(m.info["x"].toDouble(),m.info["y"].toDouble());
            }
            ensure(ids.size()>=2,"请先查询或恢复同一产品的两个点位");
            bool ok=false;auto a=QInputDialog::getItem(this,"点位剖面","起点",ids,0,false,&ok);if(!ok)return;
            auto b=QInputDialog::getItem(this,"点位剖面","终点",ids,1,false,&ok);if(!ok)return;
            p.line<<coords.at(ids.indexOf(a))<<coords.at(ids.indexOf(b));
        }else{
            auto tr=transform(prod.wkt);
            for(auto pt:pending){auto q=tr.transform(pt);p.line<<QPointF(q.x(),q.y());}
        }
        append(p,prod);
    }
    void begin(){
        if(canvas->mapTool()!=tool){previous=canvas->mapTool();canvas->setMapTool(tool);}
        drawing=true;pending.clear();line->reset(Qgis::GeometryType::Line);marker->reset();
        plot->data=Profile();plot->update();summary->clear();detail->setText("左键添加顶点，右键完成，Esc 取消。使用当前选中的可见 LOS 产品。");
    }
    void click(QgsPointXY pt,Qt::MouseButton button){
        if(drawing){
            if(button==Qt::RightButton){ensure(pending.size()>=2,"至少需要两个不同顶点");compute(false);}
            else if(button==Qt::LeftButton){pending<<pt;line->addPoint(pt);}
        }else if(button==Qt::LeftButton&&!plot->data.samples.isEmpty()){
            auto q=transform(wkt).transform(pt);double best=1e300;int index=0;
            const auto& values=plot->data.samples;
            for(int i=0;i<values.size();++i){auto xy=values.at(i).xy;double d=std::hypot(xy.x()-q.x(),xy.y()-q.y());if(d<best){index=i;best=d;}}
            locate(index);
        }
    }
    void write(QString ext,QByteArray bytes){
        auto path=QFileDialog::getSaveFileName(this,"导出剖面","LOS_profile."+ext,"*."+ext);
        if(path.isEmpty())return;
        if(!path.endsWith("."+ext,Qt::CaseInsensitive))path+="."+ext;
        QSaveFile file(path);ensure(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit(),"导出失败");detail->setText(path);
    }
    void save(){
        QJsonArray all;
        for(auto& p:profiles){
            QJsonArray xy;for(auto q:p.line)xy.append(QJsonValue(QJsonArray{q.x(),q.y()}));
            all.append(QJsonObject{{"product",p.identity},{"xy",xy},{"method",p.method},{"step",p.step},{"width",p.width},{"dem",p.dem}});
        }
        ensure(!all.isEmpty(),"尚无剖面");write("loslines",QJsonDocument(all).toJson());
    }
    void restore(){
        Product prod(points->active());
        QFile f(QFileDialog::getOpenFileName(this,"按当前产品重新采样",{},"*.loslines"));if(f.fileName().isEmpty())return;
        ensure(f.open(QIODevice::ReadOnly),"文件不可读");int old=profiles.size();
        for(auto v:QJsonDocument::fromJson(f.readAll()).array()){
            auto o=v.toObject();if(o["product"].toString()!=prod.identity)continue;
            Profile p;p.step=o["step"].toDouble();p.width=o["width"].toDouble();p.method=o["method"].toInt();
            if(!o["dem"].toString().isEmpty()){
                ensure(!dem.isEmpty(),"请先选择原剖面使用的 DEM");p.dem=dem;
            }
            for(auto pair:o["xy"].toArray()){auto a=pair.toArray();ensure(a.size()==2&&a[0].isDouble()&&a[1].isDouble(),"顶点无效");p.line<<QPointF(a[0].toDouble(),a[1].toDouble());}
            append(p,prod);
        }
        ensure(profiles.size()>old,"文件中没有当前产品的剖面");
    }
    void leave(){
        drawing=false;pending.clear();line->hide();marker->hide();
        if(canvas->mapTool()==tool){if(previous)canvas->setMapTool(previous.data());else canvas->unsetMapTool(tool);}
    }
public:
    Profiles(Dock* d,QgsMapCanvas* c,QWidget* parent):QDockWidget("LOS 形变剖面",parent),points(d),canvas(c){
        setObjectName("LosProfiles");tool=new QgsMapToolEmitPoint(c);
        line=new QgsRubberBand(c,Qgis::GeometryType::Line);line->setColor(QColor("#9422bd"));line->setWidth(3);
        marker=new QgsRubberBand(c,Qgis::GeometryType::Point);marker->setIcon(QgsRubberBand::ICON_CIRCLE);marker->setIconSize(14);marker->setColor(QColor("#ea6700"));marker->setWidth(3);
        auto page=new QWidget;setWidget(page);auto layout=new QVBoxLayout(page);auto row=new QHBoxLayout;layout->addLayout(row);
        auto button=[&](QString title,std::function<void()> fn){auto b=new QPushButton(title);row->addWidget(b);connect(b,&QPushButton::clicked,this,[this,fn]{guard(fn);});};
        step->setRange(1,1000000);step->setValue(80);width->setRange(0,100000);width->setValue(320);width->setEnabled(false);
        method->addItems({"单像元","均值","中位数"});
        connect(method,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this](int i){width->setEnabled(i>0);});
        row->addWidget(list);row->addWidget(new QLabel("间距 m"));row->addWidget(step);row->addWidget(method);row->addWidget(new QLabel("全宽 m"));row->addWidget(width);
        button("绘制",[this]{begin();});button("两点",[this]{compute(true);});
        button("DEM",[this]{dem=QFileDialog::getOpenFileName(this,"选择同坐标系高程 (m)，取消清空",{},"*.tif *.tiff");detail->setText(dem.isEmpty()?"已清空 DEM":dem);});
        row->addStretch();row=new QHBoxLayout;layout->addLayout(row);
        button("重算",[this]{
            auto p=plot->data;ensure(!p.samples.isEmpty(),"请选择已生成的剖面");
            Product prod(QDir(p.dir));ensure(prod.identity==p.identity,"产品已更换");
            p.method=method->currentIndex();p.width=p.method?width->value():0;p.step=step->value();p.dem=dem;
            append(p,prod);
        });
        button("删除",[this]{int i=list->currentIndex();if(i<0)return;QSignalBlocker b(list);profiles.removeAt(i);list->removeItem(i);showLine(list->currentIndex());});
        button("保存",[this]{save();});button("恢复",[this]{restore();});
        button("CSV",[this]{ensure(!plot->data.samples.isEmpty(),"请选择剖面");write("csv",plot->data.exportCsv());});
        button("PNG",[this]{
            ensure(!plot->data.samples.isEmpty(),"请选择剖面");QImage image(2400,1200,QImage::Format_RGB32);QPainter p(&image);p.scale(2,2);p.setFont(QFont("Microsoft YaHei",10));plot->draw(p,1200,600);p.end();
            QBuffer bytes;bytes.open(QIODevice::WriteOnly);ensure(image.save(&bytes,"PNG"),"PNG 编码失败");write("png",bytes.data());
        });
        button("退出",[this]{hide();});row->addStretch();
        for(auto label:{summary,detail}){label->setTextFormat(Qt::PlainText);label->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);}
        layout->addWidget(summary);layout->addWidget(plot,1);layout->addWidget(detail);
        plot->locate=[this](int i){guard([&]{locate(i);});};
        connect(list,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this](int i){guard([&]{showLine(i);});});
        connect(tool,&QgsMapToolEmitPoint::canvasClicked,this,[this](QgsPointXY pt,Qt::MouseButton b){guard([&]{click(pt,b);});});
        connect(this,&QDockWidget::visibilityChanged,this,[this](bool on){
            if(!on){leave();return;}
            if(canvas->mapTool()!=tool){previous=canvas->mapTool();canvas->setMapTool(tool);}
            guard([&]{showLine(list->currentIndex());});
        });
        connect(c,&QgsMapCanvas::destinationCrsChanged,this,[this]{if(isVisible())guard([&]{showLine(list->currentIndex());});});
        auto esc=new QShortcut(QKeySequence(Qt::Key_Escape),this);esc->setEnabled(false);connect(this,&QDockWidget::visibilityChanged,esc,&QShortcut::setEnabled);
        connect(esc,&QShortcut::activated,this,[this]{guard([&]{showLine(list->currentIndex());});});
    }
    void start(){show();raise();if(profiles.isEmpty())begin();}
};
}
