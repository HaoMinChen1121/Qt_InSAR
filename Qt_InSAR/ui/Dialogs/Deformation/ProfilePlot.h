#pragma once
#include "services/Deformation/ProfileStats.h"
#include <QPainter>
#include <QMouseEvent>
#include <QWidget>
#include <QPainterPath>
#include <QWheelEvent>
namespace losprobe {
class Plot:public QWidget{
    double left=0,right=0;
    int drag=-1;
    static constexpr int margin=82;
    double length()const{return data.samples.isEmpty()?0:data.samples.last().distance;}
    double end()const{return right>left?right:length();}
    double at(int x)const{return left+(end()-left)*qBound(0.,(x-margin)/double(width()-margin-28),1.);}
    void range(double start,double span){
        span=qMin(length(),qMax(span,qMin(length(),data.step*3)));
        left=qBound(0.,start,length()-span);right=left+span;update();
    }
public:
    Profile data;
    QVector<Profile> others;
    Diagnostics stats{Profile()};
    int current=-1;
    bool trend=false,shade=false,flags=true;
    double threshold=2;
    std::function<void(int)> locate;
    Plot(){setMinimumSize(610,252);setMouseTracking(true);setToolTip("滚轮缩放距离轴，左键拖动平移，双击全景。红圈为超阈值候选。");}
    void reset(){left=right=0;drag=-1;current=-1;update();}
    void assign(const Profile& p){data=p;others.clear();stats=Diagnostics(p);reset();setMinimumHeight(p.dem.isEmpty()?252:328);}
    void reveal(double d){
        if(d<left||d>end()){double span=end()-left;range(qBound(0.,d-span*.5,length()-span),span);}
    }
    static double nice(double raw){
        if(!(raw>0))return 1;
        double base=std::pow(10.,std::floor(std::log10(raw)));
        for(double k:{1.,2.,2.5,5.,10.})if(k*base>=raw)return k*base;
        return base*10;
    }
    void draw(QPainter& p,int w,int h,bool output=false){
        p.fillRect(0,0,w,h,Qt::white);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#203851"));
        if(data.samples.isEmpty()){p.drawText(rect(),Qt::AlignCenter,"左击添加顶点，右击完成，或选择两个已有点位");return;}
        auto font=p.font();font.setPixelSize(output?15:12);p.setFont(font);
        const auto& rows=data.samples;
        int W=w-margin-28;
        auto X=[&](double d){return margin+W*(d-left)/(end()-left);};
        const QColor blue("#1567ae"),orange("#dc691b"),green("#067768"),purple("#8241aa"),ink("#283f53"),red("#c42247");
        const QColor extra[]={QColor("#b22d91"),QColor("#40852d"),QColor("#927139"),QColor("#4850cd")};
        QString title=data.name+"   "+data.methodName()+QString("   间距 %1 m   全宽 %2 m    A → A′    正值朝向卫星").arg(data.step).arg(data.width);
        p.drawText(12,17,title);
        int y0=22;
        if(output){
            p.drawText(12,39,stats.label());y0+=25;
            p.drawText(12,62,QString("产品 %1    显示 %2 – %3 km    全线本地趋势 %4 mm/km    有效 %5 / %6").arg(QFileInfo(data.dir).fileName()).arg(left/1000,0,'f',3).arg(end()/1000,0,'f',3).arg(Diagnostics::fmt(data.slope)).arg(data.valid).arg(rows.size()));y0+=23;
        }
        int cursor=12;
        auto key=[&](QString text,QColor color){
            int span=p.fontMetrics().horizontalAdvance(text)+22;
            if(cursor+span>w){cursor=12;y0+=20;}
            p.setPen(color);p.drawText(cursor,y0+12,text);cursor+=span;
        };
        key(stats.n?"━ 配对本地 (mm)":"━ 本地 LOS (mm)",blue);
        if(stats.n){key("┄ 推算 ASF (配对)",orange);key("━ 配对差 (mm)",green);}
        if(trend)key("┄ 全线本地拟合",ink);
        if(shade)key("本地 ±1σ 带内离散",blue);
        if(flags&&stats.n)key(QString("○ |差| ≥ %1 mm").arg(threshold),red);
        if(!data.dem.isEmpty())key("DEM (m)",purple);
        for(int i=0;i<others.size();++i)key("━ "+others[i].name+" 本地 "+others[i].methodName()+QString(" %1/%2m").arg(others[i].step).arg(others[i].width),extra[i]);
        int panes=1+int(stats.n>0)+int(!data.dem.isEmpty());
        int top=y0+36,gap=output?32:19,H=(h-top-39-gap*(panes-1))/panes;
        double tick=nice((end()-left)/1000/qMax(2,W/115));
        using F=double Station::*;
        auto panel=[&](int k,F field,QColor col,QString unit){
            bool main=k==0,diff=field==&Station::delta;
            double low=1e300,high=-1e300;
            auto add=[&](double v){if(std::isfinite(v)){low=qMin(low,v);high=qMax(high,v);}};
            auto fit=[&](double d){return stats.intercept+data.slope*d/1000;};
            for(auto& s:rows)if(s.distance>=left&&s.distance<=end()){
                add(s.*field);
                if(main){add(s.asf);if(shade){add(s.local-s.sd);add(s.local+s.sd);}}
            }
            if(main){
                if(trend){add(fit(left));add(fit(end()));}
                for(auto& o:others)for(auto& s:o.samples)if(s.distance>=left&&s.distance<=end())add(s.local);
            }
            double t=top+k*(H+gap);
            QRectF box(margin,t,W,H);p.fillRect(box,QColor("#f7f9fc"));
            if(low>high){p.setPen(ink);p.drawText(box,Qt::AlignCenter,"当前区间无有效值");return;}
            int count=qMax(2,H/(output?38:26));
            double step;
            if(diff){
                double m=qMax(.001,qMax(std::abs(low),std::abs(high)));step=nice(m/(count/2));
                high=step*std::ceil(m/step);low=-high;
            }else{
                if(high-low<.001){low-=.5;high+=.5;}
                step=nice((high-low)/count);low=std::floor(low/step)*step;high=std::ceil(high/step)*step;
            }
            auto Y=[&](double v){return t+H*(high-v)/(high-low);};
            p.setPen(col);p.drawText(5,int(t+H/2)+4,unit);
            for(int j=0;j<=qRound((high-low)/step);++j){
                double v=low+j*step;bool zero=std::abs(v)<step*1e-6;
                p.setPen(QPen(zero?QColor("#52647a"):QColor("#d9e2ec"),zero?1.4:1,zero?Qt::DashLine:Qt::SolidLine));
                p.drawLine(QPointF(margin,Y(v)),QPointF(w-28,Y(v)));p.setPen(ink);
                p.drawText(QRectF(20,Y(v)-10,55,20),Qt::AlignRight|Qt::AlignVCenter,QString::number(zero?0:v,'g',6));
            }
            p.save();p.setClipRect(box.adjusted(-1,-1,1,1));
            for(double d:stats.bends){p.setPen(QPen(QColor("#8d7bab"),1,Qt::DotLine));p.drawLine(QPointF(X(d),t),QPointF(X(d),t+H));}
            if(main&&shade){
                QPainterPath band;QVector<QPointF> bottom;
                auto flush=[&]{if(bottom.isEmpty())return;for(int j=bottom.size()-1;j>=0;--j)band.lineTo(bottom[j]);band.closeSubpath();bottom.clear();};
                for(auto& s:rows){
                    if(!std::isfinite(s.sd)){flush();continue;}
                    QPointF pt(X(s.distance),Y(s.local+s.sd));if(bottom.isEmpty())band.moveTo(pt);else band.lineTo(pt);
                    bottom<<QPointF(pt.x(),Y(s.local-s.sd));
                }
                flush();p.fillPath(band,QColor(26,126,210,50));
            }
            auto curve=[&](const Profile& pr,F field,QColor c,bool dashed=false){
                QPainterPath path;bool fresh=true;p.setPen(QPen(c,output?1.7:1.35,dashed?Qt::DashLine:Qt::SolidLine));
                for(auto& s:pr.samples){
                    if(!std::isfinite(s.*field)){fresh=true;continue;}
                    QPointF pt(X(s.distance),Y(s.*field));if(fresh){path.moveTo(pt);p.drawPoint(pt);}else path.lineTo(pt);fresh=false;
                }
                p.drawPath(path);
            };
            curve(data,field,col);
            if(main){
                if(stats.n)curve(data,&Station::asf,orange,true);
                for(int j=0;j<others.size();j++)curve(others[j],&Station::local,extra[j]);
                if(trend&&std::isfinite(data.slope)){p.setPen(QPen(ink,1.6,Qt::DashLine));p.drawLine(QPointF(margin,Y(fit(left))),QPointF(w-28,Y(fit(end()))));}
            }
            if(diff&&flags){p.setPen(QPen(red,1.4));for(auto& s:rows)if(std::abs(s.delta)>=threshold)p.drawEllipse(QPointF(X(s.distance),Y(s.delta)),3,3);}
            p.restore();
        };
        panel(0,stats.n?&Station::common:&Station::local,blue,"mm");
        if(stats.n)panel(1,&Station::delta,green,"mm");
        if(!data.dem.isEmpty())panel(panes-1,&Station::elevation,purple,"m");
        p.setPen(ink);
        for(int j=0;j<100;++j){
            double d=(std::ceil(left/1000/tick)+j)*tick;if(d>end()/1000+1e-9)break;
            p.drawText(QRectF(X(1000*d)-35,h-32,70,20),Qt::AlignCenter,QString::number(d,'g',7));
        }
        p.drawText(6,h-17,"距离 km");
        double prev=-100;
        for(int i=0;i<stats.bends.size();++i){
            double x=X(stats.bends[i]);if(x<margin-1||x>w-27||x-prev<38)continue;
            prev=x;p.setPen(purple);p.drawText(QRectF(x-20,top-21,40,18),Qt::AlignCenter,i==0?"A":i==stats.bends.size()-1?"A′":"V"+QString::number(i));
        }
        if(!output&&current>=0&&current<rows.size()){int x=qRound(X(rows[current].distance));if(x>=margin&&x<=w-28){p.setPen(QPen(ink,1,Qt::DotLine));p.drawLine(x,top,x,h-36);}}
    }
    void paintEvent(QPaintEvent*)override{QPainter p(this);draw(p,width(),height());}
    void wheelEvent(QWheelEvent* e)override{
        if(!length())return;double d=at(e->position().x()),ratio=e->angleDelta().y()>0?.7:1/.7;
        range(d-(d-left)*ratio,(end()-left)*ratio);e->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent*)override{reset();}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton)drag=e->x();}
    void mouseReleaseEvent(QMouseEvent*)override{drag=-1;}
    void mouseMoveEvent(QMouseEvent* e)override{
        if(data.samples.isEmpty()||!locate)return;
        if(drag>=0){range(left+at(drag)-at(e->x()),end()-left);drag=e->x();return;}
        double d=at(e->x());int i=qMin(data.samples.size()-1,int(d/data.step));
        if(i+1<data.samples.size()&&d-data.samples.at(i).distance>data.samples.at(i+1).distance-d)++i;
        locate(i);
    }
};
}
