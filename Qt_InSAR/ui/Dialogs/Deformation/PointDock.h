#pragma once
#include "ui/Ribbon/IconManager.h"
#include "algorithms/Deformation/LosProbe.h"
#include <qgsmapcanvas.h>
#include <qgsmaptoolemitpoint.h>
#include <qgsdistancearea.h>
#include <qgsproject.h>
#include <qgsrubberband.h>
#include <qgsrasterlayer.h>
#include <QGraphicsSimpleTextItem>
#include <QDockWidget>
#include <QTableWidget>
#include <QComboBox>
#include <QColorDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QFileDialog>
#include <QLabel>
#include <QPushButton>
#include <QBoxLayout>
#include <QPointer>
#include <functional>
#include <QApplication>
#include <QShortcut>
#include <QGraphicsScene>
#include <QHeaderView>
#include <QScrollBar>
#include <QSpinBox>
#include <QGraphicsDropShadowEffect>
namespace losprobe {
class Dock:public QDockWidget {
    friend class Profiles;
    friend class Regions;
    friend class AsfDock;
    QgsMapCanvas* canvas;
    QgsMapToolEmitPoint* tool;
    QPointer<QgsMapTool> previous;
    QTableWidget* table=new QTableWidget;
    QLabel* note=new QLabel;
    QComboBox *window=new QComboBox,*shape=new QComboBox;
    QColor color=QColor("#ffb400");
    QStringList headers={"编号","标注","经度","纬度","行","列","本地 mm","共同基准本地 mm","推算 ASF mm","本地−ASF mm","掩膜","等级","原因码","参考区","窗口边长","有效数","窗口内像元","均值 mm","中位数 mm","总体标准差 mm","产品目录"};
    struct Mark{QJsonObject info;QStringList values;QgsPointXY pos;QgsRubberBand* dot;QGraphicsSimpleTextItem* label;};
    QVector<Mark> marks;
    int serial=0,mode=0;
    QSpinBox* diameter=new QSpinBox;
    QgsPolylineXY vertices;
    QgsRubberBand* sketch;
    QgsCoordinateReferenceSystem crs()const{return canvas->mapSettings().destinationCrs();}
    void warn(QString s){note->setText(s);note->setToolTip(s);}
    template<class F> void attempt(F fn){
        try{fn();}catch(const QgsCsException&){warn("坐标变换失败，请核对地图坐标系");}
        catch(const std::exception& e){warn(QString::fromUtf8(e.what()));}
    }
    QDir active(){
        auto lyr=QgsProject::instance()->mapLayer(canvas->property("sampleId").toString());
        ensure(lyr&&canvas->layers().contains(lyr),"请先在图层树中选择可见的 LOS 产品波段");
        QFileInfo file(lyr->source().section('|',0,0));
        auto dir=file.dir();
        const bool nisar=!dir.exists("displacement.qsar")&&dir.exists("nisar.qsar");
        auto catalog=stage::read(dir.filePath(nisar?"nisar.qsar":"displacement.qsar"));
        if(nisar)ensure(gunwCatalog(catalog)&&file.fileName()=="los_mm.tif","请选择可见的 GUNW LOS 毫米位移图层");
        for(auto v:catalog["bands"].toArray())
            if(v.toObject()["file"].toString()==file.fileName())return dir;
        throw std::runtime_error("请选择 LOS 位移产品或 GUNW 的 los_mm.tif");
    }
    void position(){
        for(auto& m:marks){
            auto p=canvas->getCoordinateTransform()->transform(m.pos);
            m.label->setPos(p.x()+8,p.y()-19);
        }
    }
    void remove(int i){
        if(i<0||i>=marks.size())return;
        auto m=marks.takeAt(i);delete m.dot;delete m.label;table->removeRow(i);
    }
    void clearMarks(){while(!marks.isEmpty())remove(marks.size()-1);}
    void add(Product& product,QJsonObject obj){
        auto local=QgsCoordinateReferenceSystem::fromWkt(product.wkt);
        auto proj=QgsProject::instance();
        QgsPointXY point(obj["x"].toDouble(NAN),obj["y"].toDouble(NAN));
        auto data=product.sample(point.x(),point.y(),obj["size"].toInt());
        auto ll=QgsCoordinateTransform(local,QgsCoordinateReferenceSystem::fromEpsgId(4326),proj).transform(point);
        auto pos=QgsCoordinateTransform(local,crs(),proj).transform(point);
        auto id=obj["id"].toString(),text=obj["text"].toString();
        for(auto& m:marks)ensure(m.values[0]!=id,"编号重复，请先清空点位再恢复");
        ensure(id.startsWith("P")&&id.mid(1).toInt()>0&&id.mid(1).toInt()<100000000,"编号无效");
        serial=qMax(serial,id.mid(1).toInt());
        QStringList values{id,text,num(ll.x()),num(ll.y())};values+=data;values<<product.path;
        auto dot=new QgsRubberBand(canvas,Qgis::GeometryType::Point);
        dot->setIcon(obj["square"].toBool()?QgsRubberBand::ICON_BOX:QgsRubberBand::ICON_CIRCLE);
        dot->setIconSize(diameter->value());dot->setWidth(3);QColor c(obj["color"].toString());dot->setColor(c);
        dot->addPoint(pos);dot->show();
        auto label=canvas->scene()->addSimpleText(id+" "+text.left(28));label->setBrush(c);label->setZValue(1001);
        auto halo=new QGraphicsDropShadowEffect;halo->setOffset(0,0);halo->setBlurRadius(4);
        halo->setColor(c.lightness()>120?Qt::black:Qt::white);label->setGraphicsEffect(halo);
        int i=marks.size();marks.append(Mark{obj,values,pos,dot,label});
        table->insertRow(i);
        for(int j=0;j<values.size();j++){
            auto item=new QTableWidgetItem(values[j].isEmpty()&&j!=1?"—":values[j]);
            item->setToolTip(headers[j]+"  "+item->text());
            if(!values[j].isEmpty()&&j>=2&&j<=19){
                int precision=j<=3?7:j==9?4:((j>=6&&j<=8)||j>=17)?3:0;
                item->setText(QString::number(values[j].toDouble(),'f',precision));
                item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
            }
            table->setItem(i,j,item);
        }
        table->selectRow(i);table->scrollToItem(table->item(i,2));position();
        warn(id+"  "+QFileInfo(product.path).fileName()+(values[6].isEmpty()?" · 中心无效，邻域单独统计":" · 正值朝向卫星"));
    }
    void finish(){
        if(mode<2)return;
        ensure(vertices.size()>=(mode==2?2:3),"距离至少两点，面积至少三点");
        if(mode==3){
            auto ring=vertices;ring<<ring.first();
            ensure(QgsGeometry::fromPolygonXY({ring}).isGeosValid(),"多边形相交或退化，请重新绘制");
        }
        QgsDistanceArea calc;calc.setSourceCrs(crs(),QgsProject::instance()->transformContext());
        ensure(calc.setEllipsoid("WGS84"),"无法使用 WGS84 椭球");
        auto value=mode==2?calc.measureLine(vertices):std::abs(calc.measurePolygon(vertices));
        warn((mode==2?"椭球距离 ":"椭球面积 ")+num(value)+(mode==2?" m":" m²"));
        vertices.clear();
    }
    void click(QgsPointXY p,Qt::MouseButton button){
        if(button==Qt::RightButton){if(mode>=2)finish();else stop();return;}
        if(button!=Qt::LeftButton)return;
        if(mode>=2){
            if(vertices.isEmpty())sketch->reset(mode==2?Qgis::GeometryType::Line:Qgis::GeometryType::Polygon);
            vertices<<p;sketch->addPoint(p);warn(QString("已选 %1 个顶点，右键结束").arg(vertices.size()));return;
        }
        if(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)){
            auto screen=canvas->getCoordinateTransform();
            auto cursor=screen->transform(p);
            int best=-1;double radius=14;
            for(int i=0;i<marks.size();++i){
                auto xy=screen->transform(marks[i].pos);
                double dist=std::hypot(xy.x()-cursor.x(),xy.y()-cursor.y());
                if(dist<=radius){radius=dist;best=i;}
            }
            ensure(best>=0,"附近未找到查询点");
            table->selectRow(best);table->scrollToItem(table->item(best,2));
            warn(marks[best].values[0]+" · "+marks[best].values.last());return;
        }
        Product product(active());
        auto local=QgsCoordinateReferenceSystem::fromWkt(product.wkt);
        auto q=QgsCoordinateTransform(crs(),local,QgsProject::instance()).transform(p);
        QString text;
        if(mode==1){bool ok=false;text=QInputDialog::getText(this,"添加标注","文字",QLineEdit::Normal,{},&ok);if(!ok)return;}
        add(product,{{"id",QString("P%1").arg(serial+1,3,10,QChar('0'))},{"identity",product.identity},
            {"x",q.x()},{"y",q.y()},{"text",text},{"size",window->currentData().toInt()},
            {"color",color.name()},{"square",shape->currentIndex()==1}});
    }
    void save(bool asCsv){
        ensure(!marks.isEmpty(),"尚无查询点");
        auto file=QFileDialog::getSaveFileName(this,"保存",asCsv?"LOS_points.csv":"LOS_points.lospts",asCsv?"CSV (*.csv)":"点位 (*.lospts)");
        if(file.isEmpty())return;
        ensure(file.endsWith(asCsv?".csv":".lospts",Qt::CaseInsensitive),"文件扩展名不正确");
        QByteArray bytes=QByteArray::fromHex("efbbbf")+csv(headers);QJsonArray rows;
        for(auto& m:marks){bytes+=csv(m.values);rows.append(m.info);}
        if(!asCsv)bytes=QJsonDocument(rows).toJson();
        QSaveFile out(file);ensure(out.open(QIODevice::WriteOnly)&&out.write(bytes)==bytes.size()&&out.commit(),"保存失败");
        warn("已保存 "+file);
    }
    void restore(){
        Product product(active());
        QFile file(QFileDialog::getOpenFileName(this,"恢复当前产品点位",{},"点位 (*.lospts)"));
        if(file.fileName().isEmpty())return;
        ensure(file.open(QIODevice::ReadOnly),"无法读取点位");
        auto rows=QJsonDocument::fromJson(file.readAll()).array();int before=marks.size();
        try{
            for(auto v:rows)if(v.toObject()["identity"].toString()==product.identity)add(product,v.toObject());
            ensure(marks.size()>before,"未找到与当前产品匹配的点位");
        }catch(...){while(marks.size()>before)remove(marks.size()-1);throw;}
        warn(QString("恢复当前产品 %1 点，已重新读取栅格").arg(marks.size()-before));
    }
    void stop(){
        vertices.clear();sketch->reset();
        if(canvas->mapTool()==tool){if(previous)canvas->setMapTool(previous.data());else canvas->unsetMapTool(tool);}
    }
public:
    Dock(QgsMapCanvas* c,QWidget* parent):QDockWidget("LOS 点位与测量",parent),canvas(c){
        setObjectName("LosPointDock");tool=new QgsMapToolEmitPoint(c);sketch=new QgsRubberBand(c);
        sketch->setColor(QColor(0,160,210,155));sketch->setWidth(2);
        auto page=new QWidget;setWidget(page);auto layout=new QVBoxLayout(page);auto row=new QHBoxLayout;
        layout->addLayout(row);auto split=new QHBoxLayout;split->setSpacing(0);layout->addLayout(split);
        auto fixed=new QTableView;split->addWidget(fixed);split->addWidget(table,1);layout->addWidget(note);note->setTextFormat(Qt::PlainText);
        table->setColumnCount(headers.size());table->setHorizontalHeaderLabels(headers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);table->setAlternatingRowColors(true);
        fixed->setModel(table->model());fixed->setSelectionModel(table->selectionModel());
        fixed->setSelectionBehavior(QAbstractItemView::SelectRows);fixed->setSelectionMode(QAbstractItemView::SingleSelection);
        fixed->setEditTriggers(QAbstractItemView::NoEditTriggers);fixed->setAlternatingRowColors(true);
        for(auto view:{fixed,static_cast<QTableView*>(table)}){
            view->verticalHeader()->hide();view->verticalHeader()->setDefaultSectionSize(28);
            view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
            view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        }
        fixed->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        fixed->setColumnWidth(0,76);fixed->setColumnWidth(1,120);fixed->setFixedWidth(198);
        fixed->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        for(int j=0;j<headers.size();++j){
            if(j<2)table->hideColumn(j);else fixed->hideColumn(j);
            if(j>=2)table->setColumnWidth(j,qMax(table->fontMetrics().horizontalAdvance(headers[j])+32,j==20?380:j==2||j==3?136:j>=10&&j<=16?70:108));
        }
        connect(fixed->verticalScrollBar(),&QScrollBar::valueChanged,table->verticalScrollBar(),&QScrollBar::setValue);
        connect(table->verticalScrollBar(),&QScrollBar::valueChanged,fixed->verticalScrollBar(),&QScrollBar::setValue);
        connect(fixed,&QTableView::doubleClicked,this,[this](QModelIndex i){canvas->setCenter(marks[i.row()].pos);canvas->refresh();});
        diameter->setRange(5,26);diameter->setValue(12);diameter->setSuffix(" px");
        connect(diameter,QOverload<int>::of(&QSpinBox::valueChanged),this,[this](int size){
            for(int i=0;i<marks.size();++i)marks[i].dot->setIconSize(size+(i==table->currentRow()?5:0));
        });
        for(int n:{1,3,5,9})window->addItem(QString("%1×%1").arg(n),n);
        shape->addItems({"圆形","方形"});row->addWidget(new QLabel("邻域"));row->addWidget(window);row->addWidget(shape);row->addWidget(diameter);
        auto button=[&](QString name,std::function<void()> fn){
            auto b=new QPushButton(name);
            if (name == QStringLiteral("导出 CSV")) b->setIcon(IconManager::icon("asf/table-export"));
            if (name == QStringLiteral("保存")) b->setIcon(IconManager::icon("project/device-floppy"));
            row->addWidget(b);connect(b,&QPushButton::clicked,this,[this,fn]{attempt(fn);});
        };
        button("颜色",[this]{auto v=QColorDialog::getColor(color,this);if(v.isValid())color=v;});
        button("删除",[this]{remove(table->currentRow());});
        button("清空",[this]{if(QMessageBox::question(this,"清空","清空内存中的点位？")==QMessageBox::Yes)clearMarks();});
        button("保存",[this]{save(false);});button("恢复",[this]{restore();});button("导出 CSV",[this]{save(true);});
        button("退出工具",[this]{stop();warn("已退出，双击表格行定位");});row->addStretch();
        auto escape=new QShortcut(QKeySequence(Qt::Key_Escape),this);
        escape->setEnabled(false);connect(this,&QDockWidget::visibilityChanged,escape,&QShortcut::setEnabled);
        connect(escape,&QShortcut::activated,this,[this]{stop();warn("已退出工具");});
        connect(table,&QTableWidget::currentCellChanged,this,[this](int row,int,int prev,int){
            if(prev>=0&&prev<marks.size())marks[prev].dot->setIconSize(diameter->value());
            if(row>=0&&row<marks.size())marks[row].dot->setIconSize(diameter->value()+5);
        });
        connect(table,&QTableWidget::cellDoubleClicked,this,[this](int i,int){canvas->setCenter(marks[i].pos);canvas->refresh();});
        connect(tool,&QgsMapToolEmitPoint::canvasClicked,this,[this](QgsPointXY p,Qt::MouseButton b){attempt([&]{click(p,b);});});
        connect(c,&QgsMapCanvas::extentsChanged,this,[this]{position();});
        connect(c,&QgsMapCanvas::destinationCrsChanged,this,[this]{stop();attempt([this]{
            for(auto& m:marks){
                QgsPointXY ll(m.values[2].toDouble(),m.values[3].toDouble());
                m.pos=QgsCoordinateTransform(QgsCoordinateReferenceSystem::fromEpsgId(4326),crs(),QgsProject::instance()).transform(ll);
                m.dot->reset(Qgis::GeometryType::Point);m.dot->addPoint(m.pos);
            }position();
        });});
        connect(this,&QDockWidget::visibilityChanged,this,[this](bool visible){if(!visible)stop();
            for(auto& m:marks){m.dot->setVisible(visible);m.label->setVisible(visible);}});
    }
    void start(int action){
        show();raise();stop();mode=action;previous=canvas->mapTool();canvas->setMapTool(tool);
        warn(mode>=2?"左键添加顶点，右键完成，退出工具清除测量":"选择 LOS 子波段后左键取点，Shift+单击选点，双击表格定位，Esc 退出");
    }
};
}
