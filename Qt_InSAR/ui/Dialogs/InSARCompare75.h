#pragma once
#include "services/grd/SarMapSource.h"
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace audit75 {
enum Quantity { Los, Coherence, Wrapped, Unwrapped };
struct Comparison {
    QImage images[3];
    QString error;
    int valid=0;
    double bias=0,rmse=0,limit=0,deltaLimit=0,resultant=0;
};
inline double wrap(double angle){
    return std::atan2(std::sin(angle),std::cos(angle));
}
inline QRgb palette(double value,Quantity kind,double limit){
    if(kind==Wrapped){
        const double hue=0.5+wrap(value)/(2*std::acos(-1.));
        return QColor::fromHsvF(hue>=1?0:hue,.86,.94).rgb();
    }
    if(kind==Coherence){
        int v=qRound(255*value);
        return qRgb(v,v,v);
    }
    int c=qRound(255*(1-std::min(1.,std::abs(value)/limit)));
    return value<0?qRgb(c,c,255):qRgb(255,c,c);
}
inline Comparison compare(const QString &first,const QString &second,Quantity mode,bool allowRadar=false){
    using namespace sar74::mapio;
    Comparison out;
    try{
        GDALAllRegister();
        auto load=[](const QString &file){
            Dataset d(static_cast<GDALDataset*>(GDALOpen(file.toUtf8(),GA_ReadOnly)),GDALClose);
            require(d&&EQUAL(d->GetDriver()->GetDescription(),"GTiff")&&d->GetRasterCount()==1
                &&!GDALDataTypeIsComplex(d->GetRasterBand(1)->GetRasterDataType()),"仅支持单波段实数 TIFF");
            return d;
        };
        auto a=load(first),b=load(second);
        int w=a->GetRasterXSize(),h=a->GetRasterYSize();
        require(w==b->GetRasterXSize()&&h==b->GetRasterYSize(),"影像宽高不同，请先对齐格网");
        const auto *sa=a->GetSpatialRef(),*sb=b->GetSpatialRef();
        double ga[6],gb[6];
        const bool ta=a->GetGeoTransform(ga)==CE_None,tb=b->GetGeoTransform(gb)==CE_None;
        if(!sa&&!sb&&!ta&&!tb){
            require(allowRadar&&a->GetGCPCount()==0&&b->GetGCPCount()==0,
                    "无投影及仿射格网。仅已确认同网格的无定位雷达影像可手动启用行列对比");
        }else{
            require(sa&&sb&&sa->IsSame(sb)&&ta&&tb,"坐标系或仿射定位不一致");
            grid(a.get(),ga);grid(b.get(),gb);
            for(int i=0;i<6;++i){
                double tolerance=std::abs(ga[i<3?1:5])*1e-7/((i==1||i==5)?std::max(w,h):1);
                require(std::abs(ga[i]-gb[i])<=tolerance,"格网原点或像元间距不一致");
            }
            auto interpretation=[](GDALDataset* ds){
                auto s=ds->GetMetadataItem("AREA_OR_POINT");
                return s?QString::fromUtf8(s):QStringLiteral("Area");
            };
            require(interpretation(a.get())==interpretation(b.get()),"像元定位约定不一致");
        }
        auto units=[](GDALDataset* ds){return QString::fromUtf8(ds->GetRasterBand(1)->GetUnitType()).trimmed().toLower();};
        const auto ua=units(a.get()),ub=units(b.get());
        require(ua==ub,"波段单位声明不一致");
        if(mode==Wrapped||mode==Unwrapped)
            require(ua.isEmpty()||ua=="rad"||ua=="radian"||ua=="radians","相位只接受弧度");
        if(mode==Coherence)require(ua.isEmpty()||ua=="1"||ua=="unitless"||ua=="dimensionless","相干系数要求无量纲");
        const double scale=std::min({1.,1200./w,900./h});
        const int x=std::max(1,qRound(w*scale)),y=std::max(1,qRound(h*scale)),n=x*y;
        QVector<double> values[3];
        auto read=[&](GDALRasterBand* band,QVector<double>& data){
            data.resize(n);
            QVector<GByte> mask(n);
            auto mb=band->GetMaskBand();
            require(mb&&band->RasterIO(GF_Read,0,0,w,h,data.data(),x,y,GDT_Float64,0,0)==CE_None
                &&mb->RasterIO(GF_Read,0,0,w,h,mask.data(),x,y,GDT_Byte,0,0)==CE_None,"栅格或有效掩膜读取失败");
            int has=0;
            const double nd=band->GetNoDataValue(&has),factor=band->GetScale(),shift=band->GetOffset();
            for(int i=0;i<n;++i){
                if(!mask[i]||(has&&data[i]==nd))data[i]=std::numeric_limits<double>::quiet_NaN();
                else data[i]=data[i]*factor+shift;
            }
        };
        read(a->GetRasterBand(1),values[0]);read(b->GetRasterBand(1),values[1]);
        values[2].fill(std::numeric_limits<double>::quiet_NaN(),n);
        double sine=0,cosine=0;
        QVector<double> absMain,absDelta;
        for(int i=0;i<n;++i){
            const double left=values[0][i],right=values[1][i];
            if(!std::isfinite(left)||!std::isfinite(right))continue;
            if(mode==Coherence&&(left<0||left>1||right<0||right>1))continue;
            double delta=right-left;
            if(!std::isfinite(delta))continue;
            if(mode==Wrapped){
                delta=wrap(delta);
                sine+=std::sin(delta);cosine+=std::cos(delta);
            }
            out.valid++;out.bias+=delta;out.rmse+=delta*delta;
            values[2][i]=delta;
            absMain<<std::abs(left)<<std::abs(right);absDelta<<std::abs(delta);
        }
        require(out.valid>0,"预览采样无共同有效像元，请检查掩膜、数值范围与单位");
        out.bias=mode==Wrapped?std::atan2(sine,cosine):out.bias/out.valid;
        out.resultant=std::hypot(sine,cosine)/out.valid;
        out.rmse=std::sqrt(out.rmse/out.valid);
        auto limit=[](QVector<double>& v){
            auto pos=v.begin()+int(std::ceil(0.98*v.size()))-1;
            std::nth_element(v.begin(),pos,v.end());
            if(*pos>0)return *pos;
            const double peak=*std::max_element(v.begin(),v.end());
            return peak>0?peak:1.;
        };
        out.limit=mode==Wrapped?std::acos(-1.):mode==Coherence?1.:limit(absMain);
        out.deltaLimit=(mode==Wrapped||mode==Coherence)?out.limit:limit(absDelta);
        for(int k=0;k<3;++k){
            QImage im(x,y,QImage::Format_ARGB32);
            require(!im.isNull(),"预览图像分配失败");
            im.fill(Qt::transparent);
            for(int row=0;row<y;++row){
                auto line=reinterpret_cast<QRgb*>(im.scanLine(row));
                for(int col=0;col<x;++col){
                    int i=row*x+col;
                    if(std::isfinite(values[2][i]))
                        line[col]=palette(values[k][i],k==2&&mode==Coherence?Los:mode,k==2?out.deltaLimit:out.limit);
                }
            }
            out.images[k]=im;
        }
    }catch(const std::exception& e){out.error=QString::fromUtf8(e.what());}
    catch(...){out.error="读取或对比失败";}
    return out;
}
class CompareDialog:public QDialog {
    QLabel *panes[3],*message=new QLabel;
    QComboBox *combo=new QComboBox;
    QCheckBox *radar=new QCheckBox("已确认无定位雷达影像行列配准");
    QPushButton *run=new QPushButton("对比");
    QString files[2];
    QFutureWatcher<Comparison> watcher;
    Comparison result;
    void redraw(){
        for(int i=0;i<3;++i){
            if(result.images[i].isNull())panes[i]->clear();
            else panes[i]->setPixmap(QPixmap::fromImage(result.images[i]).scaled(panes[i]->size(),Qt::KeepAspectRatio,Qt::FastTransformation));
        }
    }
    void reset(){
        result={};redraw();
        message->setText("请选择同单位、同格网、同参考基准的两个单波段 TIFF。透明区域为非共同有效像元。");
    }
    void resizeEvent(QResizeEvent *e) override{QDialog::resizeEvent(e);redraw();}
public:
    explicit CompareDialog(QWidget *parent):QDialog(parent){
        setWindowTitle("InSAR 对比 · 共同有效区");resize(1150,560);
        auto layout=new QGridLayout(this);
        combo->addItems({"LOS 位移（同单位）","相干系数 [0,1]","缠绕相位（rad）","解缠相位（rad）"});
        layout->addWidget(combo,0,0);layout->addWidget(radar,0,1);layout->addWidget(run,0,2);
        for(int i=0;i<3;++i){
            if(i<2){
                auto button=new QPushButton(i?"选择 B":"选择 A");
                layout->addWidget(button,1,i);
                connect(button,&QPushButton::clicked,this,[this,i,button]{
                    auto path=QFileDialog::getOpenFileName(this,"选择波段",{},"TIFF (*.tif *.tiff *.TIF *.TIFF)");
                    if(path.isEmpty())return;
                    files[i]=path;button->setToolTip(path);
                    button->setText(QString(i?"B · ":"A · ")+button->fontMetrics().elidedText(QFileInfo(path).fileName(),Qt::ElideMiddle,240));
                    reset();
                });
            }else layout->addWidget(new QLabel("差值 B − A"),1,i,Qt::AlignCenter);
            panes[i]=new QLabel;panes[i]->setAlignment(Qt::AlignCenter);
            panes[i]->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
            panes[i]->setStyleSheet("background:#27303b");
            layout->addWidget(panes[i],2,i);layout->setColumnStretch(i,1);
        }
        layout->setRowStretch(2,1);message->setWordWrap(true);message->setTextFormat(Qt::PlainText);
        layout->addWidget(message,3,0,1,3);
        connect(combo,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this]{reset();});
        connect(radar,&QCheckBox::toggled,this,[this]{reset();});
        connect(run,&QPushButton::clicked,this,[this]{
            if(files[0].isEmpty()||files[1].isEmpty()){message->setText("请先选择 A 与 B");return;}
            reset();setEnabled(false);message->setText("正在生成共同有效区预览…");
            watcher.setFuture(QtConcurrent::run(compare,files[0],files[1],Quantity(combo->currentIndex()),radar->isChecked()));
        });
        connect(&watcher,&QFutureWatcher<Comparison>::finished,this,[this]{
            result=watcher.result();setEnabled(true);
            if(!result.error.isEmpty()){message->setText(result.error);return;}
            redraw();
            const bool phase=combo->currentIndex()==Wrapped;
            const auto legend=phase?QStringLiteral("相位与差值均为周期色环 ±π，差值已缠绕，偏差为圆均值"):
                (combo->currentIndex()==Coherence?QStringLiteral("相干黑 0 → 白 1"):QString("A、B 共用 ±%1").arg(result.limit,0,'g',5))
                +QString("，差值 ±%1，蓝负、白零、红正").arg(result.deltaLimit,0,'g',5);
            message->setText(QString("%1\n预览共同有效 %2 / %3，偏差 %4，RMSE %5（仅采样统计）")
                .arg(legend).arg(result.valid).arg(result.images[0].width()*result.images[0].height())
                .arg(phase&&result.resultant<1e-10?QStringLiteral("未定义"):QString::number(result.bias,'g',6)).arg(result.rmse,0,'g',6));
        });
        reset();
    }
};
}
