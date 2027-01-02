#pragma once
#include <QScreen>
#include <QGuiApplication>
#include <QDialog>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QTextStream>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>

namespace sar74 {
inline void sizeDialog(QDialog& d,double width,double height){
    d.setWindowFlag(Qt::WindowMaximizeButtonHint,true);
    auto parent=d.parentWidget();
    auto screen=parent?QGuiApplication::screenAt(parent->mapToGlobal(parent->rect().center())):nullptr;
    if(!screen)screen=QGuiApplication::primaryScreen();
    if(!screen)return;
    auto area=screen->availableGeometry();
    d.resize(qRound(area.width()*width),qRound(area.height()*height));
    d.move(area.center()-d.rect().center());
}
using Series = QVector<QVector<double>>;
inline QString numeric(double v){return std::isfinite(v)?QString::number(v,'g',16):QString();}
inline QString quoted(QString s){return '"'+s.replace("\"","\"\"")+'"';}
inline bool aligned(const QStringList& names,const Series& data){
    if(names.isEmpty()||names.size()!=data.size()||data.first().isEmpty())return false;
    for(const auto& s:data)if(s.size()!=data.first().size())return false;
    return true;
}
inline QColor lineColor(int i){return QColor::fromHsv((210+137*i)%360,210,178);}
class Plot : public QWidget {
public:
    Series values;
    double x0=0,x1=1,y0=0,y1=1;
    QString xLabel,yLabel;
    bool histogram=false;
    Series distances;double cursor=-1;
    explicit Plot(QWidget* parent):QWidget(parent){setMinimumSize(520,260);}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.fillRect(rect(),Qt::white);
        const QRectF r(90,30,width()-145,height()-90);
        p.setPen(Qt::black);
        p.drawText(8,17,yLabel);
        p.drawText(0,height()-25,width(),23,Qt::AlignCenter,xLabel);
        for(int k=0;k<=5;++k){
            double a=k*.2,x=r.left()+r.width()*a,y=r.bottom()-r.height()*a;
            p.setPen(QColor(218,225,232));
            p.drawLine(QPointF(x,r.top()),QPointF(x,r.bottom()));
            p.drawLine(QPointF(r.left(),y),QPointF(r.right(),y));
            p.setPen(Qt::black);
            p.drawText(QRectF(0,y-11,83,22),Qt::AlignRight|Qt::AlignVCenter,QString::number(y0+(y1-y0)*a,'g',5));
            p.drawText(QRectF(x-50,r.bottom()+4,100,21),Qt::AlignCenter,QString::number(x0+(x1-x0)*a,'g',5));
        }
        p.setRenderHint(QPainter::Antialiasing);
        for(int i=0;i<values.size();++i){
            const auto& s=values[i];
            QPainterPath path;bool connected=false;
            p.setPen(QPen(lineColor(i),1.6));
            for(int j=0;j<s.size();++j){
                if(!std::isfinite(s[j])){connected=false;continue;}
                double x=r.left()+r.width()*(distances.size()>i?distances[i][j]/x1:histogram?(j+.5)/s.size():double(j)/std::max(1,int(s.size())-1));
                double y=r.bottom()-r.height()*(s[j]-y0)/(y1-y0);
                if(connected)path.lineTo(x,y);
                else{path.moveTo(x,y);p.drawPoint(QPointF(x,y));}
                connected=true;
            }
            p.drawPath(path);
        }
        if(cursor>=0&&x1>0){double x=r.left()+cursor*r.width()/x1;p.setPen(Qt::darkGreen);p.drawLine(QPointF(x,r.top()),QPointF(x,r.bottom()));p.drawText(QPointF(x-25,20),QString::number(cursor,'f',1)+" m");}
    }
};
template<class Writer>
inline void present(QDialog& dialog,QVBoxLayout* layout,const QStringList& names,Writer write){
    QStringList labels;
    for(int i=0;i<names.size();++i)
        labels<<QString("<span style='color:%1'>■ %2</span>").arg(lineColor(i).name(),names[i].toHtmlEscaped());
    auto legend=new QLabel(labels.join("　"));legend->setWordWrap(true);layout->addWidget(legend);
    auto row=new QHBoxLayout;
    auto save=new QPushButton("导出 CSV"),close=new QPushButton("关闭");
    row->addStretch();row->addWidget(save);row->addWidget(close);layout->addLayout(row);
    QObject::connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    QObject::connect(save,&QPushButton::clicked,&dialog,[&]{
        auto path=QFileDialog::getSaveFileName(&dialog,"导出 CSV",QString(),"CSV (*.csv)");
        if(path.isEmpty())return;
        if(!path.endsWith(".csv",Qt::CaseInsensitive))path+=".csv";
        QSaveFile f(path);
        if(!f.open(QIODevice::WriteOnly)){QMessageBox::warning(&dialog,"导出失败",f.errorString());return;}
        bool ok;
        {
            QTextStream out(&f);
#if QT_VERSION < QT_VERSION_CHECK(6,0,0)
            out.setCodec("UTF-8");
#endif
            out.setGenerateByteOrderMark(true);
            write(out);out.flush();ok=out.status()==QTextStream::Ok;
        }
        if(!ok||!f.commit())QMessageBox::warning(&dialog,"导出失败",f.errorString());
    });
    sizeDialog(dialog,.65,.63);dialog.exec();
}
inline void showProfile(QWidget* parent,const QStringList& names,const Series& lines,double lengthMetres,bool db){
    if(!aligned(names,lines)||!std::isfinite(lengthMetres)||lengthMetres<0){
        QMessageBox::warning(parent,"剖面","剖面长度或序列不一致");return;
    }
    double lo=std::numeric_limits<double>::infinity(),hi=-lo;
    for(const auto& s:lines)for(double v:s)if(std::isfinite(v)){lo=std::min(lo,v);hi=std::max(hi,v);}
    if(!std::isfinite(lo)){QMessageBox::information(parent,"剖面","无有效样本");return;}
    QDialog d(parent);d.setWindowTitle("SAR 剖面对比");
    auto layout=new QVBoxLayout(&d);auto plot=new Plot(&d);
    plot->values=lines;plot->x1=lengthMetres;plot->xLabel="沿线距离 (m)";
    plot->yLabel=db?"功率 (dB)":"线性功率";
    double margin=hi>lo?(hi-lo)*.05:std::max(1e-8,std::abs(lo)*.05);
    plot->y0=lo-margin;plot->y1=hi+margin;layout->addWidget(plot,1);
    layout->addWidget(new QLabel(QString("每条剖面 %1 个采样点，断线表示无效样本。").arg(lines.first().size())));
    present(d,layout,names,[&](QTextStream& out){
        out<<"distance_m";for(auto name:names)out<<','<<quoted(name+(db?" (dB)":" (linear)"));out<<'\n';
        for(int j=0;j<lines.first().size();++j){
            out<<numeric(lengthMetres*j/std::max(1,int(lines.first().size())-1));
            for(const auto& s:lines)out<<','<<numeric(s[j]);
            out<<'\n';
        }
    });
}
struct Moments {
    int count=0;double mean=0,m2=0;
    void add(double v){double delta=v-mean;mean+=delta/++count;m2+=delta*(v-mean);}
    QString average()const{return count?numeric(mean):QString();}
};
inline void showStats(QWidget* parent,const QStringList& names,const Series& samples,bool db){
    if(!aligned(names,samples)){QMessageBox::warning(parent,"区域统计","各图层样本未对齐");return;}
    const int n=samples.first().size(),m=names.size(),bins=100;
    QVector<Moments> all(m),common(m);
    QVector<double> sq(m,0),mins(m,std::numeric_limits<double>::infinity()),maxs(m,-std::numeric_limits<double>::infinity());
    for(int j=0;j<n;++j){
        bool valid=true;
        for(int i=0;i<m;++i){
            double v=samples[i][j];if(!std::isfinite(v)){valid=false;continue;}
            all[i].add(v);mins[i]=std::min(mins[i],v);maxs[i]=std::max(maxs[i],v);
        }
        if(valid)for(int i=0;i<m;++i){
            double v=samples[i][j],delta=v-samples[0][j];common[i].add(v);sq[i]+=delta*delta;
        }
    }
    double lo=*std::min_element(mins.begin(),mins.end()),hi=*std::max_element(maxs.begin(),maxs.end());
    if(!std::isfinite(lo)){QMessageBox::information(parent,"区域统计","无有效样本");return;}
    if(hi==lo){double pad=std::max(1e-8,std::abs(lo)*.05);lo-=pad;hi+=pad;}
    const int shared=common.first().count;
    QDialog d(parent);d.setWindowTitle(db?"ROI 对比统计 (dB)":"ROI 对比统计 (线性功率)");
    auto layout=new QVBoxLayout(&d);
    layout->addWidget(new QLabel(QString("区域像元 %1　共同有效 %2　均值差及 RMSE 仅用共同有效像元，与首行比较。").arg(n).arg(shared)));
    QStringList headers={"波段","有效数","有效 %","最小","最大","均值","总体标准差","共同有效数","共同均值","均值差","RMSE"};
    auto table=new QTableWidget(m,headers.size());table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);
    auto plot=new Plot(&d);plot->histogram=true;plot->x0=lo;plot->x1=hi;
    plot->xLabel=db?"功率 (dB)":"线性功率";plot->yLabel="频率 (% 各波段有效样本)";
    for(int i=0;i<m;++i){
        auto a=all[i];
        QStringList row={names[i],QString::number(a.count),numeric(100.*a.count/n),numeric(mins[i]),numeric(maxs[i]),a.average(),
            a.count?numeric(std::sqrt(std::max(0.,a.m2/a.count))):QString(),QString::number(shared),common[i].average(),
            shared?numeric(common[i].mean-common[0].mean):QString(),shared?numeric(std::sqrt(sq[i]/shared)):QString()};
        for(int k=0;k<row.size();++k)table->setItem(i,k,new QTableWidgetItem(row[k]));
        QVector<double> freq(bins,0.);
        for(double v:samples[i])if(std::isfinite(v))++freq[std::clamp(int((v-lo)/(hi-lo)*bins),0,bins-1)];
        for(double& v:freq){v=a.count?v*100/a.count:std::numeric_limits<double>::quiet_NaN();plot->y1=std::max(plot->y1,v*1.05);}
        plot->values<<freq;
    }
    table->resizeColumnsToContents();layout->addWidget(plot,2);
    present(d,layout,names,[&](QTextStream& out){
        out<<"unit,total,"<<headers.join(',')<<'\n';
        for(int i=0;i<m;++i){
            out<<(db?"dB":"linear")<<','<<n;
            for(int k=0;k<headers.size();++k)out<<','<<quoted(table->item(i,k)->text());
            out<<'\n';
        }
        out<<"\nbin_left,bin_right";for(auto name:names)out<<','<<quoted(name+" (%)");out<<'\n';
        for(int j=0;j<bins;++j){
            out<<numeric(lo+(hi-lo)*j/bins)<<','<<numeric(lo+(hi-lo)*(j+1)/bins);
            for(const auto& s:plot->values)out<<','<<numeric(s[j]);
            out<<'\n';
        }
    });
}
}
