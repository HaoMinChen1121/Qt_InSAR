#pragma once
#include <QInputDialog>
#include <QSplitter>
#include "ui/Layers/SarObjects.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSlider>
#include <QTimer>
#include <QColorDialog>
#include <QMouseEvent>
#include <functional>
#include "renderers/SarDisplayEngine.h"
#include "services/grd/SarMapSource.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Map/SarPlots.h"
namespace sar74 {
using Values=QVector<QVector<double>>;
inline double quantity(double power,bool db){return db?10*std::log10(power):power;}
struct Frame {
    QRect region;
    QSize size;
    Values data;
    QString error;
};
inline Frame loadFrame(QVector<Source> sources,QRect r,QSize size){
    Frame f{r,size,{},{}};
    try{for(auto &src:sources)f.data.append(read(src,r,size));}
    catch(const std::exception& e){f.error=QString::fromUtf8(e.what());}
    catch(...){f.error="栅格读取失败";}
    return f;
}
inline QPair<double,double> limits(const Values& raw,bool db,bool sigma){
    QVector<double> v;
    double sum=0,sq=0;
    for(auto& a:raw)for(int i=0;i<a.size();i+=std::max(1,int(a.size()/100000))){
        if(!(a[i]>0&&std::isfinite(a[i])))continue;
        double x=quantity(a[i],db);v.append(x);sum+=x;sq+=x*x;
    }
    if(v.isEmpty())return db?qMakePair(-25.,0.):qMakePair(0.,1.);
    std::sort(v.begin(),v.end());
    double m=sum/v.size(),s=std::sqrt(std::max(0.,sq/v.size()-m*m));
    double l=sigma?m-2*s:v[int(.02*(v.size()-1))],h=sigma?m+2*s:v[int(.98*(v.size()-1))];
    if(!(h>l)){double d=db?1.:std::max(1e-10,std::abs(l)*.1);l-=d;h+=d;}
    return {l,h};
}
inline QImage thematic(const Frame& f,bool ratio,double span){
    QImage im(f.size,QImage::Format_ARGB32);im.fill(Qt::transparent);
    for(int y=0;y<im.height();++y){
        auto dst=reinterpret_cast<QRgb*>(im.scanLine(y));
        for(int x=0;x<im.width();++x){
            int i=y*im.width()+x;double a=f.data[0][i],b=f.data[1][i];
            if(!(a>0&&b>0))continue;
            double z=ratio?10*std::log10(b/a):b-a;
            int c=qRound(255*(1-std::min(1.,std::abs(z)/span)));
            dst[x]=z<0?qRgb(c,c,255):qRgb(255,c,c);
        }
    }
    return im;
}
class Canvas:public QWidget {
public:
    using QWidget::QWidget;
    std::function<void(QPainter&)> paint;
    std::function<void(QPoint,int)> pointer;
    std::function<void()> resized;
    void paintEvent(QPaintEvent*)override{QPainter p(this);if(paint)paint(p);}
    void resizeEvent(QResizeEvent*)override{if(resized)resized();}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton)pointer(e->pos(),1);}
    void mouseMoveEvent(QMouseEvent* e)override{pointer(e->pos(),0);}
    void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton)pointer(e->pos(),2);}
    void wheelEvent(QWheelEvent* e)override{if(e->angleDelta().y())pointer(e->position().toPoint(),e->angleDelta().y()>0?3:4);}
};
class Workbench:public QDialog {
    Canvas *view=new Canvas(this);
    QLabel *status=new QLabel(this),*hint=new QLabel(this);
    QComboBox *mode=new QComboBox,*unit=new QComboBox,*tool=new QComboBox,*stretch=new QComboBox;
    QComboBox* box[4];
    QDoubleSpinBox *low=new QDoubleSpinBox,*high=new QDoubleSpinBox,*gamma=new QDoubleSpinBox,*span=new QDoubleSpinBox;
    QSlider *swipe=new QSlider(Qt::Horizontal),*opacity=new QSlider(Qt::Horizontal);
    QVector<Source> sources;
    QVector<QImage> images;
    Frame frame;
    QTimer delay;
    QFutureWatcher<Frame> loader;
    int revision=0,running=-1,drag=-1;
    bool busy=false;
    QSize full;
    QRect region,startRegion;
    QPoint from,to,hover{-1,-1};
    double dx=1,dy=1;
    QColor background=QColor("#252b32");
    int layoutMode()const{return mode->currentIndex();}
    bool db()const{return unit->currentIndex()==0;}
    int panes()const{return layoutMode()==2?4:layoutMode()==1?2:1;}
    QRect panel(int k)const{
        int w=view->width()/(panes()>1?2:1),h=view->height()/(panes()==4?2:1);
        return {k%2*w,k/2*h,w,h};
    }
    QRect target(int k)const{
        auto p=panel(k);
        double scale=std::min(p.width()/(region.width()*dx),p.height()/(region.height()*dy));
        QRect t(0,0,std::max(1,qRound(region.width()*dx*scale)),std::max(1,qRound(region.height()*dy*scale)));
        t.moveCenter(p.center());return t;
    }
    QPoint pixel(QPoint pos,int k)const{
        auto t=target(k);
        return region.topLeft()+QPoint(std::clamp(int((pos.x()-t.x()+.5)*region.width()/t.width()),0,region.width()-1),
            std::clamp(int((pos.y()-t.y()+.5)*region.height()/t.height()),0,region.height()-1));
    }
    void schedule(){
        ++revision;delay.start(65);
        view->update();
    }
    void request(){
        if(sources.isEmpty()||busy)return;
        busy=true;running=revision;
        auto sz=target(0).size().boundedTo(region.size()).boundedTo(QSize(2048,1536));
        hint->setText("正在读取可见范围…");
        loader.setFuture(QtConcurrent::run([s=sources,r=region,sz]{return loadFrame(s,r,sz);}));
    }
#include "ui/Map/SarAnalysis.inc"
    void select(){
        auto path=box[0]->currentData().toString();
        invalidate();
        drag=-1;hover={-1,-1};status->clear();images.clear();frame={};sources.clear();++revision;view->update();
        int count=layoutMode()==0?1:layoutMode()==2?4:2;
        swipe->setEnabled(layoutMode()==3||layoutMode()==4);
        span->setEnabled(layoutMode()>=5);
        for(int i=0;i<4;++i)box[i]->setEnabled(i<count);
        try{
            for(int i=0;i<count;++i){
                if(box[i]->currentData().toString().isEmpty())throw std::runtime_error("请添加或选择 RD / RTC 线性功率成果");
                Source src;src.path=box[i]->currentData().toString();src.name=box[i]->currentText();sources.append(src);
            }
            full=validate(sources,dx,dy);
            region=QRect(QPoint(),full);
            if(path!=reference){
                reference=path;marks.clear();
                for(auto v:archive.value(path).toArray()){
                    auto m=Mark::parse(v.toObject(),full);if(!m.points.isEmpty())marks<<m;
                }
                sync(0);
            }else if(notify)notify();
            schedule();
        }catch(const std::exception& e){sources.clear();if(notify)notify();hint->setText(QString::fromUtf8(e.what()));}
    }
    void render(bool automatic){
        if(frame.data.isEmpty()||sources.size()!=frame.data.size())return;
        if(automatic&&stretch->currentIndex()!=2){
            auto range=limits(frame.data,db(),stretch->currentIndex()==1);
            low->setValue(range.first);high->setValue(range.second);
        }
        if(high->value()<=low->value()&&layoutMode()<5){hint->setText("拉伸上限应大于下限");return;}
        images.clear();
        if(layoutMode()>=5){
            images.append(thematic(frame,layoutMode()==6,span->value()));
            hint->setText(QString("蓝 −%1    白 0    红 +%1    %2").arg(span->value()).arg(layoutMode()==6?"10 log₁₀(B/A) · dB":"B − A · 线性功率"));
        }else{
            sarDisplay::Recipe r;r.db=db();r.gamma=gamma->value();r.a.low=low->value();r.a.high=high->value();
            for(auto& a:frame.data){
                QVector<float> v(a.size());std::copy(a.cbegin(),a.cend(),v.begin());
                images.append(sarDisplay::colorize(r,frame.size,v,{},std::make_shared<std::atomic_bool>(false)));
            }
            hint->setText("滚轮缩放 · 拖动平移或选区 · 同步十字线 · 拉伸按当前视野联合抽样");
        }
        view->update();
    }
    void draw(QPainter& p){
        p.fillRect(view->rect(),background);
        if(sources.isEmpty())return;
        for(int i=0;i<panes();++i){
            QRect t=target(i);p.save();p.setClipRect(panel(i));
            if(!images.isEmpty()){
                QRectF dst(t.x()+(frame.region.x()-region.x())*double(t.width())/region.width(),
                    t.y()+(frame.region.y()-region.y())*double(t.height())/region.height(),
                    frame.region.width()*double(t.width())/region.width(),frame.region.height()*double(t.height())/region.height());
                p.setOpacity(opacity->value()/100.);p.drawImage(dst,images[i]);
                if(layoutMode()==3||layoutMode()==4){
                    bool vertical=layoutMode()==3;
                    int cut=swipe->value()*(vertical?t.width():t.height())/100;
                    QRect clip=t;if(vertical)clip.setWidth(cut);else clip.setHeight(cut);
                    p.save();p.setClipRect(clip,Qt::IntersectClip);p.setOpacity(1);p.fillRect(t,background);p.setOpacity(opacity->value()/100.);p.drawImage(dst,images[1]);p.restore();
                    p.setPen(Qt::yellow);
                    if(vertical)p.drawLine(t.x()+cut,t.top(),t.x()+cut,t.bottom());
                    else p.drawLine(t.left(),t.y()+cut,t.right(),t.y()+cut);
                }
            }
            p.setOpacity(1);p.setPen(QColor("#50e0cb"));
            if(region.contains(hover)){
                int x=t.x()+int((hover.x()-region.x()+.5)*t.width()/region.width());
                int y=t.y()+int((hover.y()-region.y()+.5)*t.height()/region.height());
                p.drawLine(x,t.top(),x,t.bottom());p.drawLine(t.left(),y,t.right(),y);
            }
            auto label=panel(i).adjusted(5,5,-5,0);label.setHeight(23);
            p.fillRect(label,QColor(0,0,0,160));p.setPen(Qt::white);
            p.drawText(label,Qt::AlignVCenter,layoutMode()>=3?mode->currentText():QString(QChar('A'+i))+"  "+sources[i].name);
            // Store locations on the A grid. ROI corners are pixel edges, profile endpoints are pixel centres.
            p.setClipRect(t,Qt::IntersectClip);
            p.setRenderHint(QPainter::Antialiasing);
            auto mapPoint=[&](double x,double y){
                return QPointF(t.x()+(x-region.x())*t.width()/region.width(),
                               t.y()+(y-region.y())*t.height()/region.height());
            };
            auto paintMark=[&](const Mark& m,bool selected){
                if(!m.visible||m.points.isEmpty())return;
                auto center=[&](QPoint u){return mapPoint(u.x()+.5,u.y()+.5);};
                QPainterPath path;
                if(m.area){
                    auto r=m.bounds();QRectF rect(mapPoint(r.x(),r.y()),mapPoint(r.right()+1.,r.bottom()+1.));
                    path.addRect(rect);auto c=m.color;c.setAlpha(35);p.fillRect(rect,c);
                }else{
                    path.moveTo(center(m.points.first()));for(auto u:m.points)path.lineTo(center(u));
                }
                p.setPen(QPen(Qt::black,selected?5:4));p.drawPath(path);
                p.setPen(QPen(m.color,selected?3:2));p.drawPath(path);
                p.setBrush(m.color);p.setPen(Qt::black);
                for(auto u:m.points)p.drawEllipse(center(u),4,4);
                auto tag=[&](QPoint u,QString text){
                    auto pt=center(u);QRectF r(pt.x()+5,pt.y()-23,p.fontMetrics().horizontalAdvance(text)+10,21);
                    p.fillRect(r,QColor(0,0,0,205));p.setPen(Qt::white);p.drawText(r,Qt::AlignCenter,text);
                };
                tag(m.points.first(),m.name+(m.area?"":" P1"));
                if(!m.area&&m.points.size()>1)tag(m.points.last(),"P"+QString::number(m.points.size()));
                p.setBrush(Qt::NoBrush);
            };
            for(int j=0;j<marks.size();++j)paintMark(marks[j],objects->currentIndex()==j);
            if(!draft.isEmpty()){
                auto pts=draft;if(region.contains(hover))pts<<hover;
                paintMark({"折线",Qt::cyan,false,true,pts},true);
            }
            if(drag>=0&&tool->currentIndex()>=1&&tool->currentIndex()<=2)
                paintMark({"绘制",Qt::yellow,tool->currentIndex()==1,true,{pixel(from,drag),pixel(to,drag)}},true);
            p.restore();
        }
    }
    QTimer query;
    QFutureWatcher<Frame> probe;
    int probeRevision=-1;
    QStringList labels()const{
        QStringList n;for(auto s:sources)n<<s.name;return n;
    }
    void inspect(){
        if(probe.isRunning()||sources.isEmpty()||!region.contains(hover))return;
        probeRevision=revision;
        probe.setFuture(QtConcurrent::run([s=sources,h=hover]{return loadFrame(s,QRect(h,QSize(1,1)),QSize(1,1));}));
    }
    void display(Frame f,bool logScale,bool line,double length,QStringList names){
        if(!f.error.isEmpty()){hint->setText(f.error);return;}
        if(logScale)for(auto& a:f.data)for(auto& x:a)x=quantity(x,true);
        if(line)showProfile(this,names,f.data,length,logScale);
        else showStats(this,names,f.data,logScale);
    }
public:
    static Frame profile(QVector<Source> s,QPoint a,QPoint b){
        int n=std::max(std::abs(b.x()-a.x()),std::abs(b.y()-a.y()));
        Frame f;f.data.resize(s.size());
        auto point=[=](int i){return a+(b-a)*(i/double(std::max(1,n)));};
        for(int i=0;i<=n;i+=256){
            int end=std::min(i+255,n);
            auto r=QRect(QPoint(std::min(point(i).x(),point(end).x()),std::min(point(i).y(),point(end).y())),
                    QSize(std::abs(point(i).x()-point(end).x())+1,std::abs(point(i).y()-point(end).y())+1));
            auto part=loadFrame(s,r,r.size());if(!part.error.isEmpty())return part;
            for(int j=i;j<=end;++j){
                auto p=point(j)-r.topLeft();
                for(int k=0;k<s.size();++k)f.data[k].append(part.data[k][p.y()*r.width()+p.x()]);
            }
        }
        return f;
    }
private:
    void finish(QPoint a,QPoint b){
        int action=tool->currentIndex();
        if(action<=2){submit({a,b},action==1);return;}
        if(action==3){
            if(draft.isEmpty()||draft.last()!=b)draft<<b;
            hint->setText("逐点单击，点击完成折线进行采样");return;
        }
        int i=objects->currentIndex();if(i<0||!marks[i].visible)return;
        auto m=marks[i];
        if(action==4){for(auto &v:m.points)v+=b-a;}
        else{
            auto dist=[a](QPoint u){return std::hypot(double(u.x()-a.x()),double(u.y()-a.y()));};
            auto it=std::min_element(m.points.begin(),m.points.end(),[&](QPoint u,QPoint v){return dist(u)<dist(v);});
            *it=b;
        }
        for(auto v:m.points)if(!QRect(QPoint(),full).contains(v)){hint->setText("移动超出影像边界");return;}
        if(!m.error().isEmpty()){hint->setText(m.error());return;}
        marks[i]=m;sync(i);hint->setText("已更新位置，可点击重算");
    }
    void pointer(QPoint pos,int e){
        if(sources.isEmpty())return;
        int k=drag;
        if(k<0)for(int j=0;j<panes();++j)if(target(j).contains(pos)){k=j;break;}
        if(k<0){hover={-1,-1};view->update();status->clear();return;}
        auto t=target(k);
        hover=pixel(pos,k);query.start(85);if(e==0&&chartBox->isVisible())chart->nearest(hover);
        if(e==1){drag=k;from=to=pos;startRegion=region;}
        if(e>=3){
            drag=-1;
            QSize size=(region.size()*(e==3?.75:4./3)).expandedTo(QSize(4,4)).boundedTo(full);
            region=QRect(hover-QPoint(qRound((hover.x()-region.x())*double(size.width())/region.width()),
                qRound((hover.y()-region.y())*double(size.height())/region.height())),size);
        }else if(drag>=0){
            to={std::clamp(pos.x(),t.left(),t.right()),std::clamp(pos.y(),t.top(),t.bottom())};
            if(!tool->currentIndex())region=startRegion.translated(qRound((from.x()-pos.x())*double(region.width())/t.width()),
                qRound((from.y()-pos.y())*double(region.height())/t.height()));
            if(e==2){drag=-1;if(tool->currentIndex())finish(pixel(from,k),pixel(to,k));}
        }
        if(e>=3||(!tool->currentIndex()&&(drag>=0||e==2))){
            region.moveTo(std::clamp(region.x(),0,full.width()-region.width()),std::clamp(region.y(),0,full.height()-region.height()));
            hover=pixel(pos,k);schedule();
        }
        view->update();
    }
    void add(QStringList paths){
        for(auto path:paths){
            QFileInfo fi(path);path=fi.absoluteFilePath();
            if(box[0]->findData(path)>=0)continue;
            auto meta=rdDisplay::read(path);
            if(meta["rtcAux"].toBool())continue;
            QString title=QString("%1 · %2 %3").arg(box[0]->count()+1).arg(rdDisplay::algorithm(meta),fi.completeBaseName());
            for(int i=0;i<4;++i){
                auto c=box[i];QSignalBlocker block(c);int j=c->count();c->addItem(title,path);c->setItemData(j,path,Qt::ToolTipRole);
                if(i==j)c->setCurrentIndex(j);else if(i>j)c->setCurrentIndex(-1);
            }
        }
        select();
    }
public:
    Workbench(QWidget* parent,QStringList paths):QDialog(parent){
        setWindowTitle("SAR 成果对比 · RD / RTC");sizeDialog(*this,.92,.88);
        auto root=new QVBoxLayout(this);
        auto row=[&]{auto r=new QHBoxLayout;root->addLayout(r);return r;};
        auto top=row(),files=row(),bar=row();
        auto button=[this](QHBoxLayout* r,QString label,auto fn){
            auto b=new QPushButton(label);r->addWidget(b);connect(b,&QPushButton::clicked,this,fn);
        };
        button(top,"添加线性功率",[this]{auto f=QFileDialog::getOpenFileNames(this,"选择线性功率 GeoTIFF",{},"GeoTIFF (*.tif *.tiff)");if(!f.isEmpty())add(f);});
        mode->addItems({"单图","双窗","四窗","垂直卷帘","水平卷帘","B−A 线性差","B/A 比值 dB"});
        tool->addItems({"平移","ROI 统计","剖面","折线剖面","移动所选","编辑节点"});
        top->addWidget(mode);top->addWidget(tool);
        button(files,"清除标记",[this]{clearMarks();});
        button(top,"全景",[this]{if(!sources.isEmpty()){region=QRect(QPoint(),full);schedule();}});
        button(top,"视野直方图（抽样）",[this]{if(!frame.data.isEmpty()&&running==revision&&!busy)display(frame,db(),false,0,labels());});
        button(top,"背景",[this]{auto c=QColorDialog::getColor(background,this);if(c.isValid()){background=c;view->update();}});
        for(auto s:{swipe,opacity}){
            top->addWidget(new QLabel(s==swipe?"卷帘":"不透明度"));top->addWidget(s);
            s->setRange(0,100);s->setValue(s==swipe?50:100);
            connect(s,&QSlider::valueChanged,this,[this]{view->update();});
        }
        auto change=QOverload<int>::of(&QComboBox::currentIndexChanged);
        for(int i=0;i<4;++i){
            auto c=box[i]=new QComboBox;c->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
            files->addWidget(new QLabel(QString(QChar('A'+i))));files->addWidget(c,1);
            connect(c,change,this,[this]{select();});
        }
        unit->addItems({"dB","线性功率"});stretch->addItems({"P2–P98","均值 ±2σ","手动"});
        bar->addWidget(unit);bar->addWidget(stretch);
        for(auto s:{low,high,gamma,span}){
            bar->addWidget(new QLabel(s==low?"下限":s==high?"上限":s==gamma?"Gamma":"色标 ±"));
            bar->addWidget(s);s->setDecimals(s==gamma?2:8);s->setRange(-1e7,1e7);
        }
        gamma->setRange(.05,10);gamma->setSingleStep(.1);gamma->setValue(1);
        span->setMinimum(.00000001);span->setValue(.2);
        button(bar,"应用",[this]{stretch->setCurrentIndex(2);render(false);});
                auto actions=row();
        actions->addWidget(new QLabel("分析对象"));objects->setMinimumWidth(130);actions->addWidget(objects,1);
        auto edit=[this](auto fn){
            int i=objects->currentIndex();if(i<0)return;
            auto m=marks[i];fn(m);marks[i]=m;sync(i);
        };
        button(actions,"完成折线",[this]{submit(draft,false);});
        button(actions,"撤回节点",[this]{if(!draft.isEmpty())draft.removeLast();view->update();});
        button(actions,"重算",[this]{int i=objects->currentIndex();if(i>=0)analyzeSet({marks[i]});});
        button(actions,"改名",[this,edit]{edit([this](Mark& m){
            auto s=QInputDialog::getText(this,"对象名称","名称",QLineEdit::Normal,m.name).trimmed();
            if(!s.isEmpty())m.name=s.left(48);
        });});
        button(actions,"颜色",[this,edit]{edit([this](Mark& m){auto c=QColorDialog::getColor(m.color,this);if(c.isValid())m.color=c;});});
        button(actions,"显隐",[edit]{edit([](Mark& m){m.visible=!m.visible;});});
        button(actions,"删除",[this]{int i=objects->currentIndex();if(i>=0){marks.removeAt(i);sync(i);}});
        for(bool area:{false,true})button(actions,area?"可见 ROI 汇总":"可见剖面叠加",[this,area]{
            QVector<Mark> group;for(auto &m:marks)if(m.visible&&m.area==area)group<<m;analyzeSet(group);
        });
        for(bool save:{true,false})button(actions,save?"保存分析":"加载分析",[this,save]{
            auto path=save?QFileDialog::getSaveFileName(this,"保存分析",{},"JSON (*.json)"):QFileDialog::getOpenFileName(this,"加载分析",{},"JSON (*.json)");
            if(path.isEmpty())return;
            if(save){
                QSaveFile f(path);auto bytes=QJsonDocument(state()).toJson();
                if(!f.open(QIODevice::WriteOnly)||f.write(bytes)!=bytes.size()||!f.commit())hint->setText("保存失败");
            }else{
                QFile f(path);if(!f.open(QIODevice::ReadOnly)||f.size()>8388608){hint->setText("读取失败或超过 8 MB");return;}
                auto o=QJsonDocument::fromJson(f.readAll()).object();
                if(!o["objects"].isObject()||o["files"].toArray().size()!=4){hint->setText("分析文件格式错误");return;}
                restore(o);
            }
        });
        connect(tool,change,this,[this]{draft.clear();drag=-1;view->update();});
        connect(objects,change,this,[this]{view->update();});
        view->setMinimumHeight(135);auto split=new QSplitter(Qt::Vertical);split->addWidget(view);split->addWidget(chartBox);
        root->addWidget(split,1);
        auto chartLayout=new QVBoxLayout(chartBox);chartLayout->setContentsMargins(0,0,0,0);
        auto controls=new QHBoxLayout;chartLayout->addLayout(controls);
        controls->addWidget(new QLabel("联动剖面"));controls->addWidget(focusLine);
        connect(focusLine,change,this,[this](int i){chart->active=i;});
        chart->locate=[this](QPoint p){
            if(!region.contains(p)){
                region.moveCenter(p);region.moveTo(std::clamp(region.x(),0,full.width()-region.width()),std::clamp(region.y(),0,full.height()-region.height()));schedule();
            }
            hover=p;view->update();query.start(60);
        };
        button(controls,"原值 / B−A",[this]{if(chart->bands.size()>1){chart->difference=!chart->difference;plotUpdate();}else hint->setText("差值需要两个波段");});
        button(controls,"导出剖面 CSV",[this]{
            auto path=QFileDialog::getSaveFileName(this,"剖面数据",{},"CSV (*.csv)");if(path.isEmpty())return;
            QSaveFile file(path);if(!file.open(QIODevice::WriteOnly)){hint->setText(file.errorString());return;}
            QTextStream out(&file);
#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
            out.setCodec("UTF-8");
#endif
            out.setGenerateByteOrderMark(true);out<<"profile,unit,distance_m,row,col";
            for(auto n:chart->bands)out<<','<<quoted(n);
            out<<",B-A\n";
            for(auto &t:chart->traces)for(int i=0;i<t.pixels.size();++i){
                out<<quoted(t.name)<<','<<(chart->db?"dB":"linear")<<','<<numeric(t.distances[i])<<','<<t.pixels[i].y()+1<<','<<t.pixels[i].x()+1;
                for(auto &a:t.data)out<<','<<numeric(a[i]);
                out<<','<<(t.data.size()>1?numeric(t.data[1][i]-t.data[0][i]):QString())<<'\n';
            }
            out.flush();if(out.status()!=QTextStream::Ok||!file.commit())hint->setText("导出失败");
        });
        button(controls,"收起曲线",[this]{chartBox->hide();});
        legend->setWordWrap(true);legend->setMaximumHeight(50);chartLayout->addWidget(legend);
        chartLayout->addWidget(chart);chartBox->hide();
        split->setSizes({520,260});split->setChildrenCollapsible(false);
root->addWidget(hint);root->addWidget(status);
        view->setMouseTracking(true);view->paint=[this](QPainter& p){draw(p);};
        view->pointer=[this](QPoint p,int e){pointer(p,e);};view->resized=[this]{schedule();};
        connect(mode,change,this,[this]{span->setValue(layoutMode()==6?6:.2);select();});
        connect(unit,change,this,[this]{invalidate();stretch->setCurrentIndex(0);render(true);inspect();});
        connect(stretch,change,this,[this]{render(true);});
        for(auto s:{gamma,span})connect(s,&QDoubleSpinBox::editingFinished,this,[this]{render(false);});
        delay.setSingleShot(true);query.setSingleShot(true);
        connect(&delay,&QTimer::timeout,this,[this]{request();});
        connect(&query,&QTimer::timeout,this,[this]{inspect();});
        connect(&loader,&QFutureWatcher<Frame>::finished,this,[this]{
            busy=false;if(running!=revision){request();return;}
            frame=loader.result();
            if(!frame.error.isEmpty()){images.clear();hint->setText(frame.error);frame={};view->update();return;}
            render(true);
        });
        connect(&probe,&QFutureWatcher<Frame>::finished,this,[this]{
            auto f=probe.result();if(probeRevision!=revision||hover!=f.region.topLeft()){query.start(85);return;}
            if(!f.error.isEmpty()){status->setText(f.error);return;}
            QString msg=QString("行 %1   列 %2   %3").arg(hover.y()+1).arg(hover.x()+1).arg(db()?"dB":"线性功率");
            for(int i=0;i<f.data.size();++i){
                auto x=f.data[i][0];msg+=QString("    %1  %2").arg(QChar('A'+i)).arg(x>0?numeric(quantity(x,db())):"NoData");
            }
            if(f.data.size()>1&&f.data[0][0]>0&&f.data[1][0]>0){
                double a=f.data[0][0],b=f.data[1][0];msg+=QString("    线性差 %1    比值 %2 dB").arg(b-a).arg(quantity(b/a,true));
            }
            status->setText(msg);
        });
        add(paths);if(box[0]->count()>1)mode->setCurrentIndex(1);
    }
};
}
