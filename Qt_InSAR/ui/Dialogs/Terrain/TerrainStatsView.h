#pragma once
#include "algorithms/Terrain/TerrainStatistics.h"
#include <QCache>
#include <QSignalBlocker>
#include <QPainter>
#include <QComboBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QLabel>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <functional>
#include <QJsonObject>

namespace terrain {
struct ElevationRamp {
    double a=0,b=0;
    QVector<QColor> colors;
    static ElevationRamp make(const ElevationStats& s,int palette,int stretch){
        ElevationRamp r;
        r.a=s.low;r.b=s.high;
        if(stretch==1&&s.p98>s.p02){r.a=s.p02;r.b=s.p98;}
        if(stretch==2&&s.sd>0){r.a=std::max(s.low,s.mean-2*s.sd);r.b=std::min(s.high,s.mean+2*s.sd);}
        if(r.a==r.b){
            r.a-=.5;r.b+=.5;
            r.colors={QColor("#888888"),QColor("#888888")};
        }else if(palette==1)r.colors={QColor("#164f49"),QColor("#589852"),QColor("#b8c877"),QColor("#ead694"),QColor("#c08a55"),QColor("#86604b"),QColor("#f9f8f2")};
        else if(palette==2)r.colors={QColor("#34224e"),QColor("#405c95"),QColor("#248b91"),QColor("#67bd72"),QColor("#fce85c")};
        else r.colors={Qt::black,Qt::white};
        return r;
    }
};
using ApplyElevation=std::function<bool(const QString&,const ElevationRamp&)>;
struct ElevationChoice {
    QString key;
    int palette=0,stretch=0;
    ElevationRamp applied;
    QJsonObject json()const{
        if(applied.colors.isEmpty())return {};
        return {{"version",1},{"palette",palette},{"stretch",stretch},{"lower",applied.a},
                {"upper",applied.b},{"constant",applied.colors.first()==applied.colors.last()}};
    }
    static ElevationChoice from(const QString& path,const QJsonObject& o){
        ElevationStats s;s.low=o["lower"].toDouble();s.high=o["upper"].toDouble();
        const int palette=o["palette"].toInt();
        auto ramp=ElevationRamp::make(s,palette,0);
        if(o["constant"].toBool())ramp.colors={QColor("#888888"),QColor("#888888")};
        return {ElevationStats::stamp(path),palette,o["stretch"].toInt(),ramp};
    }
};
using ElevationChoices=QHash<QString,ElevationChoice>;
class TerrainStatsView:public QWidget {
    QString path,id,key;
    QCache<QString,ElevationStats>& cache;
    ApplyElevation apply;
    ElevationChoices& choices;
    std::shared_ptr<std::atomic_bool> stop;
    QLabel *summary,*chart,*legend,*message;
    QPushButton *run,*paint;
    QComboBox *palette,*stretch;
    ElevationStats stats;
    ElevationRamp ramp;
    QString num(double v)const{return QString::number(v,'g',9);}
    void preview(){
        if(!stats.valid||!stats.error.isEmpty())return;
        ramp=ElevationRamp::make(stats,palette->currentIndex(),stretch->currentIndex());
        QPixmap pix(256,100);pix.fill(QColor("#f4f7fa"));
        QPainter pen(&pix);
        const auto peak=*std::max_element(stats.bins.begin(),stats.bins.end());
        for(int i=0;i<128&&peak;++i){
            int n=int(std::ceil(70.*stats.bins[i]/peak));
            pen.fillRect(i*2,74-n,2,n,QColor("#366d91"));
        }
        QLinearGradient g(0,0,255,0);
        for(int i=0;i<ramp.colors.size();++i)g.setColorAt(double(i)/(ramp.colors.size()-1),ramp.colors[i]);
        pen.fillRect(0,82,256,16,g);pen.end();
        chart->setPixmap(pix);
        legend->setText(stats.low==stats.high?"常量高程 · "+num(stats.low)+"（中灰）":
            "色带范围  "+num(ramp.a)+" ～ "+num(ramp.b)+"  "+stats.unit);
        auto saved=choices.value(id);
        const bool same=saved.applied.a==ramp.a&&saved.applied.b==ramp.b&&saved.key==key&&saved.palette==palette->currentIndex()&&saved.stretch==stretch->currentIndex();
        message->setText(same?"已应用 · 主高程":"预览 · 点击应用更新主高程");
    }
    void showStats(const ElevationStats& s){
        stats=s;
        const bool ok=s.error.isEmpty()&&s.valid>0;
        for(QWidget* w:QList<QWidget*>{chart,legend,palette,stretch,paint,message})w->setVisible(ok);
        if(!s.error.isEmpty()){summary->setText(s.error);return;}
        QString text=QString("全量统计 · %1\n有效 %2 / %3\n覆盖率 %4%\n无效 %5").arg(s.unit).arg(s.valid).arg(s.total)
            .arg(s.total?100.*s.valid/s.total:0,0,'f',4).arg(s.total-s.valid);
        if(!ok){summary->setText(text+"\n无有效像元");return;}
        text+="\n最小 "+num(s.low)+"   最大 "+num(s.high)+"\n均值 "+num(s.mean)+"   总体标准差 "+num(s.sd);
        text+="\nP2 / P50 / P98"+QString(s.sampled?"（抽样估算）":"（全量）")+"\n"+num(s.p02)+" / "+num(s.p50)+" / "+num(s.p98);
        summary->setText(text+"\n直方图 · 全范围 128 组");
        preview();
    }
    void start(){
        if(stop){stop->store(true);run->setEnabled(false);return;}
        key=ElevationStats::stamp(path);
        cache.remove(key);
        ElevationStats pending;pending.error="正在分块统计…";showStats(pending);
        run->setText("取消统计");
        stop=std::make_shared<std::atomic_bool>(false);
        auto watcher=new QFutureWatcher<ElevationStats>(this);
        connect(watcher,&QFutureWatcher<ElevationStats>::finished,this,[this,watcher]{
            auto result=watcher->result();watcher->deleteLater();
            if(stop->load())result.error="已取消";
            else if(key!=ElevationStats::stamp(path))result.error="文件已变化，请重新统计";
            stop.reset();run->setEnabled(true);run->setText("重新统计");
            if(result.error.isEmpty())cache.insert(key,new ElevationStats(result));
            showStats(result);
        });
        watcher->setFuture(QtConcurrent::run([file=path,flag=stop]{return ElevationStats::compute(file,flag);}));
    }
public:
    void cancelForExit(){if(stop)stop->store(true);}
    ~TerrainStatsView()override{if(stop)stop->store(true);}
    TerrainStatsView(QString file,QString layer,QCache<QString,ElevationStats>& results,ApplyElevation fn,ElevationChoices& styles):
        path(file),id(layer),cache(results),apply(fn),choices(styles){
        auto box=new QVBoxLayout(this);box->setContentsMargins(4,4,4,4);
        auto label=[&]{
            auto l=new QLabel;l->setTextFormat(Qt::PlainText);l->setWordWrap(true);
            l->setTextInteractionFlags(Qt::TextSelectableByMouse);
            box->addWidget(l);return l;
        };
        run=new QPushButton("统计主高程");box->addWidget(run);
        summary=label();chart=label();chart->setScaledContents(true);
        chart->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);chart->setFixedHeight(100);
        legend=label();
        palette=new QComboBox;palette->addItems({"灰度","地形分层设色","紫蓝绿黄"});box->addWidget(palette);
        stretch=new QComboBox;stretch->addItems({"全范围","P2–P98（重合时用全范围）","均值 ± 2σ"});box->addWidget(stretch);
        paint=new QPushButton("应用到主高程");box->addWidget(paint);message=label();
        connect(run,&QPushButton::clicked,this,[this]{start();});
        for(auto combo:{palette,stretch})connect(combo,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this]{preview();});
        connect(paint,&QPushButton::clicked,this,[this]{
            if(key!=ElevationStats::stamp(path)){message->setText("文件已变化，请重新统计");return;}
            if(!apply||!apply(id,ramp)){message->setText("无法应用，请检查主高程图层");return;}
            choices.insert(id,ElevationChoice{key,palette->currentIndex(),stretch->currentIndex(),ramp});
            message->setText("已应用 · 原始高程保持不变");
        });
        key=ElevationStats::stamp(path);
        auto style=choices.value(id);
        if(style.key==key){
            QSignalBlocker pBlock(palette),sBlock(stretch);
            palette->setCurrentIndex(style.palette);stretch->setCurrentIndex(style.stretch);
        }
        if(auto saved=cache.object(key)){run->setText("重新统计");showStats(*saved);}
        else {ElevationStats initial;initial.error="按文件比例与偏移统计，不转换高程基准";showStats(initial);}
    }
};
}
