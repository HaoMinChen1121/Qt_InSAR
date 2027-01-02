#pragma once
#include "NisarDisplay.h"
#include "domain/SarProduct.h"
#include "AlosAspect.h"
#include "renderers/SarPowerCache.h"
#include <QSet>
#include <QPainterPath>
#include "domain/BurstOverlap.h"
#include "domain/Provenance.h"
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QTabWidget>
#include <QStackedWidget>
#include <QBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QCache>
#include <QRubberBand>
#include <QPointer>
#include <QTimer>
#include <gdal_priv.h>
#include <memory>
#include <complex>
#include <QMenu>
#include <QJsonArray>
#include <cmath>
#include <vector>
#include <algorithm>
#include <functional>
namespace radarPreview {
using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
inline DS read(const QString& f){return DS(static_cast<GDALDataset*>(GDALOpen(f.toUtf8(),GA_ReadOnly)),GDALClose);}
inline QString legend(QString n){
if(n=="domain_status.tif")return "0 非候选  1 原始可靠域  2 邻域补充  3 候选排除";
if(n=="alos_reason.tif")return "0 有效  1 主景无效  2 高程缺失  3 未收敛  4 几何异常  5 辅景越界  6 支撑不足";
if(n=="slope_risk.tif")return "0 未检出  1 叠掩候选  2 阴影候选";
    if(n.contains("_interp_reason"))return "1 双线性  2 中心无编号  3 越界  4 邻点无效  5 邻点无编号  6 跨域";
    if(n.contains("_los_reason"))return "1 无效  2 低等级  3 无域  4 其他域  5 保留";
    if(n.contains("_los_cycle_candidates"))return "1 左邻  2 上邻  3 双向  4 ASF  5 ASF及左邻  6 ASF及上邻  7 ASF及双向";
    if(n.contains("_los_reference"))return "1 参考像元";
    if(n.contains("_reason"))return "1 无效  2 水体  3 未知  4 未过阈值  5 排除  6 保留";
    if(n.contains("_reliability"))return "1 排除  2 相干性 <0.4  3 [0.4,0.6)  4 [0.6,0.8)  5 ≥0.8";
    if(n.contains("_conncomp")||n.contains("_components"))return "0 无域，正整数为独立连通域编号";
    if(n.contains("_mask")||n.contains("_validity"))return "0 无效  1 有效";
    return {};
}
inline QColor color(int k){
    static const QColor colors[]={"#778899","#275da7","#dd6b35","#d2a039","#9354bc","#15997d","#4b7638"};
    return colors[unsigned(k)%7];
}
using nisarView::NisarStyle;
// The manifest determines the band role even when the raster is renamed.
// Preserve legacy filename inference for standalone and older products.
inline NisarStyle nisarStyle(const QFileInfo &info,QJsonObject* entry=nullptr,QString* sensor=nullptr,QString* role=nullptr){
    if(entry)*entry={};
    if(sensor)sensor->clear();
    if(role)role->clear();
    auto declared=platform7::productForBand(info.absoluteFilePath());
    auto selected=platform7::bandForFile(declared,info.absoluteFilePath());
    if(!selected.file.isEmpty()){
        if(sensor)*sensor=declared.sensor;
        if(role)*role=selected.role;
        auto unit=selected.unit;
        if(selected.role=="los"&&unit.isEmpty()&&
           (selected.nativeFields["name"]=="los_mm"||info.fileName().endsWith("_disp_mm.tif")))unit="mm";
        const auto style=bandStyle::fromRole(selected.role,unit);
        if(style!=NisarStyle::None){
            auto b=selected.nativeFields;
            if(entry&&((style==NisarStyle::Components&&b["classes"].isArray())||
              (style!=NisarStyle::Components&&b["p02"].isDouble()&&b["p98"].isDouble())))
                *entry=b;
            return style;
        }
        if(selected.role=="mask"||selected.role=="reason"||selected.role=="reliability"||
           selected.role=="los"||selected.role=="interpolation_delta")return NisarStyle::None;
    }
    const QString n=info.fileName();
    if(info.dir().exists("alos.qsar")){
        if(n=="unw_phase.tif")return NisarStyle::Unwrapped;
        if(n.endsWith("_phase.tif")||n=="wrapped_phase_rad.tif"||n=="filtered_phase.tif")return NisarStyle::Wrapped;

        if(n=="conncomp.tif")return NisarStyle::Components;
        if(n=="coherence.tif"||n=="coherence_raw.tif")return NisarStyle::Coherence;
    }
    if(n.startsWith("S1_",Qt::CaseInsensitive)&&n.endsWith("_unw_phase.tif",Qt::CaseInsensitive))
        return NisarStyle::Unwrapped;
    if(n.startsWith("NISAR_")){
        if(n.endsWith("_ifg_filtered_phase.tif"))return NisarStyle::Wrapped;
        if(n.endsWith("_coh.tif"))return NisarStyle::Coherence;
        if(n.endsWith("_conncomp.tif"))return NisarStyle::Components;
        if(n.endsWith("_unw_phase.tif"))return NisarStyle::Unwrapped;
    }
    NisarStyle style=NisarStyle::None;
    if(n=="wrapped_phase_rad.tif"||n=="wrappedPhase.tif")style=NisarStyle::Wrapped;
    else if(n=="coherence.tif")style=NisarStyle::Coherence;
    else if(n=="connected_components.tif")style=NisarStyle::Components;
    else if(n=="los_mm.tif")style=NisarStyle::Los;
    else if(n=="unwrapped_phase_rad.tif")style=NisarStyle::Unwrapped;
    if(style==NisarStyle::None)return style;
    // A relocated QSAR may not have its original report alongside it.
    auto root=stage::read(info.dir().filePath("nisar.qsar"));
    auto item=nisarView::band(root,info.filePath());
    if(root["productType"].toString().startsWith("NISAR_")&&!item.isEmpty()){
        if(entry)*entry=item;
        return style;
    }
    QFile f(info.dir().filePath("report.json"));
    if(!f.open(QIODevice::ReadOnly))return NisarStyle::None;
    const auto report=QJsonDocument::fromJson(f.readAll()).object();
    auto product=report.value("product").toString();
    if(report.value("source").toObject().value("root").toString().startsWith("/science/LSAR/")||
       product=="RIFG"||product=="RUNW"||product=="RSLC")return style;
    return NisarStyle::None;
}
using nisarView::nisarPixel;
struct Eye:QWidget{
    double stretch=1;
    QImage image;QRectF area,visible;std::function<void(QPointF)> go;
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);p.fillRect(rect(),QColor("#eceff2"));
        if(image.isNull())return;
        QSize size=QSize(image.width(),qMax(1,qRound(image.height()*stretch))).scaled(this->size(),Qt::KeepAspectRatio);
        area=QRectF((width()-size.width())/2,(height()-size.height())/2,size.width(),size.height());
        p.drawImage(area,image);p.setPen(QPen(Qt::red,2));
        p.drawRect(QRectF(area.x()+visible.x()*area.width(),area.y()+visible.y()*area.height(),
            visible.width()*area.width(),visible.height()*area.height()).intersected(area).adjusted(0,0,-1,-1));
    }
    void mousePressEvent(QMouseEvent* e) override{
        if(go&&area.contains(e->pos()))go({(e->x()-area.x())/area.width(),(e->y()-area.y())/area.height()});
    }
    void mouseMoveEvent(QMouseEvent* e) override{if(e->buttons()&Qt::LeftButton)mousePressEvent(e);}
};
class View:public QGraphicsView{
    DS ds{nullptr,GDALClose};
    DS iq{nullptr,GDALClose};
    QString current,declaredSensor;
    bool power=false,decibels=false;
    QString alignment;
    double limitLo=0,limitHi=0;
    int mode=0;
    double ratio=1;
    QJsonArray stackRows,pairs;
    QJsonObject single;
    QCache<QString,QImage> tiles{65536};
    int w=0,h=0,has=0;double nd=0,lo=0,hi=1;
    QString key,legendText;
    QJsonObject nisarBand;
    NisarStyle nisarMode=NisarStyle::None;
    QRubberBand box{QRubberBand::Rectangle,viewport()};QPoint origin;
    bool full=true;
    QPointer<Eye> eye;
    QLabel* status;
    // Each reverse entry is the first projected cell mapping to this radar sample.
    std::vector<int> reverse;int mw=0;double gt[6]={};QString crs;
    bool good(double v)const{return std::isfinite(v)&&(!has||v!=nd);}
    QImage sample(int x,int y,int nx,int ny,int a,int b,bool init=false){
        std::vector<double> data(a*b);
        if(ds->GetRasterBand(1)->RasterIO(GF_Read,x,y,nx,ny,data.data(),a,b,GDT_Float64,0,0)!=CE_None)return {};
        if(iq&&mode==6){
            // Six native range cells per look group. Align to source column 0 across tiles.
            int first=x-x%6,end=qMin(w,((x+nx+5)/6)*6);
            std::vector<float> line(end-first);
            for(int j=0;j<b;j++){
                int row=y+int((j+.5)*ny/b);
                if(ds->GetRasterBand(1)->RasterIO(GF_Read,first,row,end-first,1,line.data(),end-first,1,GDT_Float32,0,0)!=CE_None)return {};
                for(int k=0;k<a;k++){
                    int col=x+int((k+.5)*nx/a),start=col-col%6;
                    double power=0;int count=0;
                    if(!good(line[col-first])){data[j*a+k]=NAN;continue;}
                    for(int i=start;i<qMin(start+6,end);i++){
                        double val=line[i-first];
                        if(good(val)){power+=val*val;++count;}
                    }
                    data[j*a+k]=count?std::sqrt(power/count):NAN;
                }
            }
        }else if(iq&&mode){
            std::vector<std::complex<float>> z;
            if(mode>=3){
                z.resize(a*b);
                if(iq->GetRasterBand(1)->RasterIO(GF_Read,x,y,nx,ny,z.data(),a,b,GDT_CFloat32,0,0)!=CE_None)return {};
            }
            for(int j=0;j<a*b;++j){
                auto& v=data[j];if(!good(v))continue;
                if(mode==1)v=std::log1p(v);
                else if(mode==2)v=v>0?20*std::log10(v):NAN;
                else if(mode==3)v=z[j].real();
                else if(mode==4)v=z[j].imag();
                else v=v>0?std::arg(z[j]):NAN;
            }
        }
        if(power)for(auto& value:data){
            if(!good(value)||value<=0)value=NAN;
            else if(decibels)value=10.*std::log10(value);
        }
        if(power&&limitHi>limitLo){lo=limitLo;hi=limitHi;}
        else if(init&&!nisarBand.isEmpty()){
            auto range=nisarView::limits(nisarBand);
            lo=range.first;hi=range.second;
        }else if(init){
            std::vector<double> s;
            for(auto v:data)if(good(v))s.push_back(v);
            if(!s.empty()){std::sort(s.begin(),s.end());lo=s[s.size()/50];hi=s[s.size()*49/50];}
            if(nisarMode==NisarStyle::Components){
                QJsonArray ids;
                for(double id:s)if(id>0&&std::floor(id)==id&&(ids.isEmpty()||ids.last().toDouble()!=id))ids.append(id);
                nisarBand["classes"]=ids;
                nisarBand["preview_only"]=true;
            }
        }
        if(iq&&mode==5){lo=-3.14159265;hi=3.14159265;}
        QImage im(a,b,QImage::Format_ARGB32);
        for(int i=0;i<a*b;i++){
            auto v=data[i];QRgb pixel=0;
            if(nisarMode!=NisarStyle::None){
                if(good(v))pixel=nisarPixel(nisarMode,v,lo,hi);
            }else if(good(v)){
                int g=hi>lo?int(255*std::clamp((v-lo)/(hi-lo),0.,1.)):125;
                pixel=iq&&mode==5?QColor::fromHsv((g*360/255)%360,215,232).rgb():legendText.isEmpty()?qRgb(g,g,g):color(int(std::fmod(v,7.))).rgb();
            }
            im.setPixel(i%a,i/a,pixel);
        }
        return im;
    }
    void index(QString path){
        reverse.clear();mw=0;
        if(!QFileInfo(path).isFile()||qint64(w)*h>32000000)return;
        auto d=read(path);
        if(!d||!d->GetRasterCount()||d->GetGeoTransform(gt)!=CE_None||
           QString::fromUtf8(d->GetMetadataItem("RADAR_SHAPE"))!=QString("%1x%2").arg(w).arg(h))return;
        mw=d->GetRasterXSize();int mh=d->GetRasterYSize();
        if(qint64(mw)*mh>85000000)return;
        auto s=d->GetSpatialRef();crs=s?QString::fromUtf8(s->GetName()):QString();
        reverse.assign(w*h,-1);std::vector<int> r(mw);
        for(int j=0;j<mh;j++){
            if(d->GetRasterBand(1)->RasterIO(GF_Read,0,j,mw,1,r.data(),mw,1,GDT_Int32,0,0)!=CE_None){reverse.clear();return;}
            for(int i=0;i<mw;i++)if(r[i]>0&&r[i]<=w*h&&reverse[r[i]-1]<0)reverse[r[i]-1]=j*mw+i;
        }
    }
    void zoom(double factor){
        if(!ds)return;full=false;
        double s=std::abs(transform().m11());double target=std::clamp(s*factor,.001,64.);
        scale(target/s,target/s);
    }
public:
    QTimer hover;QPoint hoverPoint;
    int sx=1,sy=1,swipe=50;
    sarDisplay::Recipe recipe;
    sarDisplay::Cancel generation=std::make_shared<std::atomic_bool>(false);
    QSet<QString> pending,failedTiles;
    int displayStride=0;
    QRectF lastVisible;
    void beginFrame(int stride){
        auto visible=mapToScene(viewport()->rect()).boundingRect();
        if(displayStride!=stride||!lastVisible.intersects(visible)){
            generation->store(true);
            generation=std::make_shared<std::atomic_bool>(false);
            pending.clear();
        }
        lastVisible=visible;displayStride=stride;
    }
    void invalidateJobs(){
        hover.stop();hoverPoint={-1,-1};generation->store(true);
        generation=std::make_shared<std::atomic_bool>(false);
        pending.clear();failedTiles.clear();tiles.clear();
    }
    ~View() override { generation->store(true); }
    void orient(sarDisplay::Orientation o){
        if(o.x==sx&&o.y==sy)return;
        auto center=mapToScene(viewport()->rect().center());
        sx=o.x;sy=o.y;
        setTransform(QTransform::fromScale(sx*std::abs(transform().m11()),sy*std::abs(transform().m22())));
        centerOn(center);viewport()->update();
    }
    void requestTile(QString id,QRect r,int stride){
        if(pending.size()>=3||pending.contains(id)||failedTiles.contains(id))return;
        pending.insert(id);
        auto job=new QFutureWatcher<QImage>(this);
        auto token=generation;
        connect(job,&QFutureWatcher<QImage>::finished,this,[this,job,id,token]{
            job->deleteLater();
            if(token!=generation)return;
            pending.remove(id);
            auto image=job->result();
            if(image.isNull()){
                failedTiles.insert(id);status->setText("分块读取失败，请检查源文件并重新应用");
            }else tiles.insert(id,new QImage(image),1+int(image.sizeInBytes()/1024));
            viewport()->update();
        });
        job->setFuture(QtConcurrent::run([s=recipe,r,stride,token]{return s.measurement?sarDisplay::rawTile(s,r,stride,token):sarDisplay::displayTile(s,r,stride,token);}));
    }
    sarDisplay::SourceCoordinates coordinates()const{
        return {viewportTransform().inverted(),{w,h}};
    }
    QRect crop;
    std::function<void(QRect)> onCrop;
    void setCrop(QRect r){
        crop=r;viewport()->update();
        if(onCrop)onCrop(r);
    }
    QPushButton *boxing=nullptr,*aspect=nullptr,*modes=nullptr,*overlap=nullptr;
    void controls(QHBoxLayout* row){
        aspect=new QPushButton("按采样间距");aspect->setCheckable(true);aspect->setChecked(true);
        modes=new QPushButton("线性幅度");
        auto menu=new QMenu(modes);modes->setMenu(menu);
        int idx=0;
        for(QString label:QStringList{"线性幅度","ln(1+A)","幅度 dB","实部 I","虚部 Q","相位 rad","多视幅度 6×1"}){
            int n=idx++;
            connect(menu->addAction(label),&QAction::triggered,this,[this,label,n]{mode=n;modes->setText(label);load(current);});
        }
        overlap=new QPushButton("重叠区");overlap->setCheckable(true);overlap->setToolTip("橙色为时间重叠，绿色为逐行有效交集。上下分别标记两段匹配行。");
        for(auto b:{aspect,modes,overlap})row->addWidget(b);
        connect(aspect,&QPushButton::clicked,this,[this]{fit();});
        connect(overlap,&QPushButton::clicked,this,[this]{viewport()->update();});
    }
    View(QLabel* label,Eye* e):eye(e),status(label){
        setScene(new QGraphicsScene(this));setMouseTracking(true);setDragMode(ScrollHandDrag);
        hover.setSingleShot(true);
        connect(&hover,&QTimer::timeout,this,[this]{
            auto token=generation;auto pt=hoverPoint;
            auto job=new QFutureWatcher<QString>(this);
            connect(job,&QFutureWatcher<QString>::finished,this,[this,token,pt,job]{
                if(token==generation&&pt==hoverPoint)status->setText(job->result());
                job->deleteLater();
            });
            job->setFuture(QtConcurrent::run([pt,recipe=this->recipe,stop=token]{
            int x=pt.x(),y=pt.y();
            QVector<float> a,b;
            QString point=QString("行 %1   列 %2   ").arg(y+1).arg(x+1);
            if(recipe.measurement){
                if(!sarDisplay::magnitudeWindow(recipe,{x,y,1,1},{1,1},a,stop)||!std::isfinite(a[0]))return point+"NoData";
                point+=(recipe.complexInput?QString("幅度 "):QString("DN "))+QString::number(a[0],'g',9);
                if(!recipe.linkedPower.path.isEmpty()){
                    if(!sarDisplay::window(recipe.linkedPower,{x,y,1,1},{1,1},b,stop)||!std::isfinite(b[0]))return point+"   成果 NoData";
                    point+=QString("   线性 %1   %2 dB").arg(b[0],0,'g',9).arg(10*std::log10(double(b[0])),0,'f',4);
                }
                return point;
            }
            if(!recipe.linkedDn.isEmpty()){
                sarDisplay::Source source;source.path=recipe.linkedDn;
                QVector<float> dn;
                point+="原始 DN "+(sarDisplay::window(source,{x,y,1,1},{1,1},dn,stop)&&std::isfinite(dn[0])?QString::number(dn[0]):QString("NoData"))+"   ";
            }
            if(!sarDisplay::window(recipe.a,{x,y,1,1},{1,1},a,stop)||!std::isfinite(a[0]))return point+"NoData";
            if(!recipe.mode)return point+QString("线性 %1    %2 dB").arg(a[0],0,'g',10).arg(10*std::log10(double(a[0])),0,'f',4);
            if(sarDisplay::window(recipe.b,{x,y,1,1},{1,1},b,stop)
               &&std::isfinite(a[0])&&std::isfinite(b[0])){
                double u=10*std::log10(double(a[0])),v2=10*std::log10(double(b[0]));
                point+=QString("VV %1 dB   VH %2 dB   比值 %3 dB   线性差 %4").arg(u,0,'f',3).arg(v2,0,'f',3).arg(u-v2,0,'f',3).arg(a[0]-b[0]);
            }else point+="NoData";
            return point;
            }));
        });
        setTransformationAnchor(AnchorUnderMouse);setResizeAnchor(AnchorViewCenter);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        if(e)e->go=[this](QPointF p){centerOn(p.x()*w,p.y()*h);};
    }
    QString classification()const{return legendText;}
    QString radarSensor()const{
        if(declaredSensor=="S1")return "Sentinel-1";
        if(declaredSensor=="ALOS1")return "ALOS-1";
        if(!declaredSensor.isEmpty())return declaredSensor.toHtmlEscaped();
        if(QFileInfo(current).fileName().startsWith("S1_",Qt::CaseInsensitive))return "Sentinel-1";
        if(QFileInfo(current).dir().exists("alos.qsar"))return "ALOS-1";
        if(QFileInfo(current).fileName().startsWith("NISAR_")||QFileInfo(current).dir().exists("nisar.qsar"))return "NISAR";
        return "SAR";
    }
    QString nisarLegend()const{
        if(nisarMode==NisarStyle::None)return {};
        QString title;
        double a=lo,b=hi;
        int stops=5;
        switch(nisarMode){
        case NisarStyle::Wrapped:title="缠绕相位 (rad)";a=-3.141592653589793;b=-a;stops=7;break;
        case NisarStyle::Coherence:title="相干性";a=0;b=1;break;
        case NisarStyle::Components:{
            auto ids=nisarBand["classes"].toArray();
            QString text=nisarBand["preview_only"].toBool()?"缩略图连通域":"连通域";
            text+=QString("（%1 个，0 无效） ").arg(ids.size());
            for(int i=0;i<qMin(ids.size(),8);++i){
                double id=ids.at(i).toDouble();
                text+=QString("<span style='color:%1'>■</span> %2　")
                    .arg(nisarView::classColor(id).name()).arg(id,0,'f',0);
            }
            return radarSensor()+" · "+text+(ids.size()>8?"…":"");
        }
        case NisarStyle::Los:title="LOS (mm) · P2–P98 对称拉伸";b=std::max(std::abs(lo),std::abs(hi));a=-b;break;
        case NisarStyle::Unwrapped:title="解缠相位 (rad) · P2–P98";break;
        default:return {};
        }
        QString html=radarSensor()+" · "+title+"　";
        for(int i=0;i<stops;++i){
            double v=a+(b-a)*i/(stops-1);
            html+=QString("<span style='color:%1'>■</span> %2　")
                .arg(QColor::fromRgb(nisarPixel(nisarMode,v,lo,hi)).name()).arg(v,0,'g',6);
        }
        return html;
    }
    void fitRect(QRectF area){
        if(area.isEmpty())return;
        double r=aspect&&aspect->isChecked()?ratio:1.;
        double k=std::min(std::max(1,viewport()->width()-4)/area.width(),
                          std::max(1,viewport()->height()-4)/(area.height()*r));
        setTransform(QTransform::fromScale(k*sx,k*r*sy));centerOn(area.center());
    }
    void fit(){if(ds){full=true;fitRect(sceneRect());}}
    void one(){if(ds){
        auto p=mapToScene(viewport()->rect()).boundingRect().center();
        full=false;if(aspect)aspect->setChecked(false);setTransform(QTransform::fromScale(sx,sy));centerOn(p);
    }}
    void step(double z){zoom(z);}
    void alignTo(QString id){alignment=id;}
    void releaseBand(){
        invalidateJobs();
        ds.reset();iq.reset();current.clear();tiles.clear();key.clear();status->clear();
        viewport()->update();
    }
    void powerStyle(bool enabled,bool db,double lower,double upper){
        power=enabled;decibels=db;limitLo=lower;limitHi=upper;
        tiles.clear();viewport()->update();
    }
    void load(QString path){
        invalidateJobs();
        nisarMode=NisarStyle::None;
        legendText.clear();
        if(path.isEmpty()){releaseBand();return;}
        if(aspect&&QFileInfo(current).absolutePath()!=QFileInfo(path).absolutePath())aspect->setChecked(true);
        pairs=QJsonArray();single=QJsonObject();
        current=path;iq.reset();ratio=1;stackRows=QJsonArray();
        auto info=QFileInfo(path);auto folder=info.dir();
        bool burst=!power&&folder.exists("burst.qsar");
        if(burst){
            auto stem=info.completeBaseName().section('_',0,-2);
            auto obj=[&](QString f){QFile file(folder.filePath(f));if(!file.open(QIODevice::ReadOnly))return QJsonObject();return QJsonDocument::fromJson(file.readAll()).object();};
            auto meta=obj(stem+".json");
            stackRows=meta["bursts"].toArray();
            pairs=meta["overlaps"].toArray();
            if(pairs.isEmpty()&&stackRows.size()>1)pairs=burstOverlap::pairs(folder,stackRows);
            if(stackRows.isEmpty())single=meta["extraction"].toObject();
            if(!stackRows.isEmpty())meta=obj(stackRows.first().toObject()["metadata"].toString());
            auto sensor=meta["sensor"].toObject();
            auto dx=sensor["rangeSpacing"].toDouble(),dy=sensor["azimuthSpacing"].toDouble();
            if(dx>0&&dy>0)ratio=dy/dx;
            if(info.completeBaseName().endsWith("_amplitude"))iq=read(folder.filePath(stem+"."+info.suffix()));
        }
        const bool alos=!power&&folder.exists("alos.qsar");
        if(alos){
            auto root=stage::read(folder.filePath("alos.qsar"));
            auto meta=root["alos"].toObject();ratio=alosui::spacing(meta).ratio();
if(info.fileName()=="ml_phase.tif")ratio*=double(meta["azLooks"].toInt(1))/std::max(1,meta["rangeLooks"].toInt(1));
        }
        if(alos&&info.completeBaseName().endsWith("_amplitude")){
            for(auto item:stage::read(folder.filePath("alos.qsar"))["bands"].toArray()){
                auto b=item.toObject();auto name=b["iq"].toString();
                if(info.fileName()==b["file"].toString()&&name==QFileInfo(name).fileName()&&name.endsWith(".tif"))
                    iq=read(folder.filePath(name));
            }
        }
        if(aspect){
            aspect->setText(alos?"近似地面比例":"按采样间距");
            aspect->setToolTip(!alos?QString():ratio==1?"缺少有效几何参数，使用原始像元比例":"按选区中心椭球面采样间距显示，关闭可查看原始行列比例");
            aspect->setVisible(burst||alos);aspect->setEnabled(ratio!=1);modes->setVisible(bool(iq));overlap->setVisible(!stackRows.isEmpty());}
        auto next=read(path);
        if(!next||next->GetRasterCount()!=1||(!recipe.complexInput&&GDALDataTypeIsComplex(next->GetRasterBand(1)->GetRasterDataType()))){
            tiles.clear();ds.reset();key.clear();if(eye){eye->image={};eye->update();}
            viewport()->update();status->setText("无法读取实数波段 "+path);return;
        }
        auto dir=QFileInfo(path).dir();QString lookup;
        for(auto name:{"filtered_quality.json","unwrap_quality.json"}){
            QFile f(dir.filePath(name));if(f.open(QIODevice::ReadOnly))
                lookup=provenance::resolve(dir,QJsonDocument::fromJson(f.readAll()).object(),"radarLookup");
        }
        if(lookup.isEmpty()&&dir.dirName()=="radar")
            lookup=QDir::cleanPath(dir.filePath("../geocoded/S1_"+QFileInfo(path).fileName().section('_',1,1)+"_radar_index.tif"));
        auto prev=mapToScene(viewport()->rect()).boundingRect().center();
        ds=std::move(next);tiles.clear();w=ds->GetRasterXSize();h=ds->GetRasterYSize();
        QString id=(!alignment.isEmpty()?alignment:lookup.isEmpty()?dir.absolutePath():lookup)+QString("|%1x%2").arg(w).arg(h);
        bool same=id==key;key=id;if(!same)index(lookup);
        nisarBand=QJsonObject{};
        QString role;
        declaredSensor.clear();
        nisarMode=power||burst?NisarStyle::None:nisarStyle(info,&nisarBand,&declaredSensor,&role);
        if(nisarMode!=NisarStyle::None){lo=0;hi=0;}
        legendText=legend(QFileInfo(path).fileName());
        if(role=="mask")legendText=legend("_mask");
        if(role=="reliability")legendText=legend("_reliability");
        if(role=="reason"&&legendText.isEmpty()&&folder.exists("unwrapped.qsar"))legendText=legend("_reason");
        nd=ds->GetRasterBand(1)->GetNoDataValue(&has);
        double factor=std::max(1.,std::max(w,h)/512.);
        if(power&&limitHi>limitLo&&!eye){lo=limitLo;hi=limitHi;}else{
        auto thumb=sample(0,0,w,h,std::max(1,int(w/factor)),std::max(1,int(h/factor)),true);
        if(eye){eye->image=thumb;eye->update();}
        }
        setSceneRect(0,0,w,h);if(!same||full)fit();else centerOn(prev);
        viewport()->update();status->setText(QString("%1 × %2  ·  行列从 1 开始").arg(w).arg(h));
    }
protected:
    void drawBackground(QPainter* p,const QRectF& r)override{
        p->fillRect(r,QColor("#e6eaee"));if(!ds)return;
        int stride=1;while(stride<1024&&stride*std::max(std::abs(transform().m11()),std::abs(transform().m22()))<.5)stride*=2;
        if(power)beginFrame(stride);
        int span=stride*256;auto t=r.intersected(sceneRect());
        for(int y=int(t.top())/span*span;y<t.bottom();y+=span)
        for(int x=int(t.left())/span*span;x<t.right();x+=span){
            int nx=std::min(span,w-x),ny=std::min(span,h-y);
            auto id=QString("%1/%2/%3").arg(x).arg(y).arg(stride);
            auto im=tiles.object(id);
            if(!im){
                if(power&&!recipe.a.path.isEmpty()){
                    requestTile(id,QRect(x,y,nx,ny),stride);
                    // Retain context while a finer level is loading.
                    if(recipe.mode!=4)for(int parent=2*stride;parent<=1024;parent*=2){
                        int step=parent*256,px=x/step*step,py=y/step*step;
                        auto old=tiles.object(QString("%1/%2/%3").arg(px).arg(py).arg(parent));
                        if(!old)continue;
                        double kx=double(old->width())/qMin(step,w-px),ky=double(old->height())/qMin(step,h-py);
                        p->drawImage(QRectF(x,y,nx,ny),*old,QRectF((x-px)*kx,(y-py)*ky,nx*kx,ny*ky));
                        break;
                    }
                    continue;
                }
                auto tile=sample(x,y,nx,ny,(nx+stride-1)/stride,(ny+stride-1)/stride);
                if(tile.isNull()){status->setText("读取分块失败");continue;}
                im=new QImage(tile);tiles.insert(id,im,1+int(tile.sizeInBytes()/1024));
            }
            if(power&&recipe.mode==4){
                auto copy=im->copy();
                int split=mapToScene(QPoint(viewport()->width()*swipe/100,0)).x();
                for(int j=0;j<copy.height();++j){
                    auto row=reinterpret_cast<QRgb*>(copy.scanLine(j));
                    for(int i=0;i<copy.width();++i)if(qAlpha(row[i])){
                        int v=sx*(x+(i+.5)*nx/copy.width()-split)<0?qRed(row[i]):qGreen(row[i]);
                        row[i]=qRgb(v,v,v);
                    }
                }
                p->drawImage(QRectF(x,y,nx,ny),copy);
            }else p->drawImage(QRectF(x,y,nx,ny),*im);
        }
        if(!stackRows.isEmpty()){
            p->save();
            for(int k=0;k<stackRows.size();++k){
                auto o=stackRows.at(k).toObject();
                int n=o["overlapPreviousRowsEstimate"].toInt(),y=o["stackFirstLine0"].toInt();
                if(k&&n>0&&overlap&&overlap->isChecked()){
                    p->fillRect(QRectF(0,y-n,w,2*n),QColor(255,157,0,93));
                    if(k<=pairs.size()){
                        int prev=stackRows.at(k-1).toObject()["stackFirstLine0"].toInt();
                        QPainterPath mask;
                        for(auto span:pairs.at(k-1).toObject()["spans0"].toArray()){
                            auto a=span.toArray();if(a.size()!=4)continue;
                            int l=a[2].toInt(),width=a[3].toInt()-l+1;
                            mask.addRect(l,prev+a[0].toInt(),width,1);
                            mask.addRect(l,y+a[1].toInt(),width,1);
                        }
                        p->fillPath(mask,QColor(0,193,133,153));
                    }
                }
                p->setPen(QPen(QColor("#b46a00"),0,Qt::DashLine));
                if(k)p->drawLine(0,y,w,y);
            }
            p->restore();
        }
        if(eye){
            auto a=mapToScene(viewport()->rect()).boundingRect().intersected(sceneRect());
            eye->stretch=transform().m22()/transform().m11();
            eye->visible={a.x()/w,a.y()/h,a.width()/w,a.height()/h};eye->update();
        }
    }
    void drawForeground(QPainter* p,const QRectF&)override{
        if(ds&&onCrop&&crop.isValid()){
            p->save();p->setPen(QPen(QColor("#ffd54f"),0));p->setBrush(QColor(255,210,30,28));
            p->drawRect(QRectF(crop));p->restore();
        }
        if(!ds||stackRows.isEmpty())return;
        p->save();p->resetTransform();
        int left=qMax(3,mapFromScene(0,0).x()+4);
        for(auto row:stackRows){
            auto o=row.toObject();
            int top=mapFromScene(0,o["stackFirstLine0"].toInt()).y();
            int height=qRound(o["lines"].toInt()*transform().m22());
            if(height<22||top+height<24||top>viewport()->height())continue;
            QRect rect(left,qMax(3,top+3),46,19);
            p->fillRect(rect,QColor(22,43,65,210));p->setPen(Qt::white);
            p->drawText(rect,Qt::AlignCenter,QString("B%1").arg(o["burstNumber"].toInt(),2,10,QChar('0')));
        }
        if(overlap&&overlap->isChecked()){
            QRect box(6,viewport()->height()-28,222,24);
            p->fillRect(box,QColor("#213245"));p->setPen(QColor("#ffbc52"));
            p->drawText(box.adjusted(8,0,0,0),Qt::AlignVCenter,"■ 时间重叠");
            p->setPen(QColor("#52efbf"));p->drawText(box.adjusted(110,0,0,0),Qt::AlignVCenter,"■ 有效交集");
        }
        p->restore();
    }
    void showEvent(QShowEvent* e)override{QGraphicsView::showEvent(e);if(full)fit();}
    void resizeEvent(QResizeEvent* e)override{QGraphicsView::resizeEvent(e);if(full)fit();}
    void wheelEvent(QWheelEvent* e)override{zoom(std::pow(1.25,e->angleDelta().y()/120.));e->accept();}
    void mousePressEvent(QMouseEvent* e)override{
        if(boxing&&boxing->isChecked()&&e->button()==Qt::LeftButton){origin=e->pos();box.setGeometry(QRect(origin,QSize()));box.show();return;}
        QGraphicsView::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e)override{
        if(box.isVisible()){
            box.hide();boxing->setChecked(false);
            auto a=mapToScene(box.geometry()).boundingRect().intersected(sceneRect());
            if(onCrop){
                if(box.width()>5&&box.height()>5&&!a.isEmpty())setCrop(coordinates().crop(box.geometry()));
                return;
            }
            if(box.width()>5&&box.height()>5&&!a.isEmpty()){full=false;fitRect(a);}
            return;
        }
        QGraphicsView::mouseReleaseEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e)override{
        if(box.isVisible()){box.setGeometry(QRect(origin,e->pos()).normalized());return;}
        QGraphicsView::mouseMoveEvent(e);if(!ds)return;
        auto pos=coordinates().pixel(e->pos());int x=pos.x(),y=pos.y();
        if(x<0||y<0||x>=w||y>=h){hover.stop();hoverPoint={-1,-1};status->clear();return;}
        if(power&&!recipe.a.path.isEmpty()){
            hover.start(90);hoverPoint=QPoint(x,y);
            status->setText(QString("行 %1   列 %2").arg(y+1).arg(x+1));return;
        }
        double v=0;
        bool ok=ds->GetRasterBand(1)->RasterIO(GF_Read,x,y,1,1,&v,1,1,GDT_Float64,0,0)==CE_None;
        QString text=QString("行 %1  列 %2    值 %3    %4%").arg(y+1).arg(x+1).arg(ok&&good(v)?QString::number(v,'g',10):"NoData").arg(std::abs(transform().m11())*100,0,'f',1);
        if(nisarMode!=NisarStyle::None){
            const QString unit=nisarMode==NisarStyle::Los?" mm":
                nisarMode==NisarStyle::Wrapped||nisarMode==NisarStyle::Unwrapped?" rad":"";
            text=radarSensor()+QString("  行 %1  列 %2    值 %3    %4%").arg(y+1).arg(x+1)
                .arg(ok&&good(v)?QString::number(v,'g',10)+unit:"NoData").arg(std::abs(transform().m11())*100,0,'f',1);
            if(radarSensor()!="Sentinel-1"){status->setText(text);return;}
        }
        auto segment=single;int local=y;
        for(auto row:stackRows){
            auto o=row.toObject();int dy=y-o["stackFirstLine0"].toInt();
            if(dy>=0&&dy<o["lines"].toInt()){segment=o;local=dy;break;}
        }
        if(!segment.isEmpty()){
            text=QString("B%1  段行 %2  源行 %3  联合行 %4  列 %5  ")
                .arg(segment["burstNumber"].toInt(),2,10,QChar('0')).arg(local+1)
                .arg(segment["firstLine0"].toInt()+local+1)
                .arg(segment.contains("stackFirstLine0")?QString::number(segment["stackFirstLine0"].toInt()+local+1):"—")
                .arg(x+1)+(ok&&good(v)?(iq?QString("原幅度 %1"):QString("掩膜 %1")).arg(v):QString("NoData"));
            if(!iq){status->setText(text);return;}
        }
        if(iq){
            std::complex<float> z;
            if(ok&&good(v)&&iq->GetRasterBand(1)->RasterIO(GF_Read,x,y,1,1,&z,1,1,GDT_CFloat32,0,0)==CE_None)
                text+=QString("   I %1   Q %2   A %3   相位 %4 rad").arg(z.real(),0,'g',9).arg(z.imag(),0,'g',9).arg(v).arg(v>0?QString::number(std::arg(z)):"—");
            status->setText(text);return;
        }
        int k=reverse.empty()?-1:reverse[y*w+x];
        if(k>=0){
            double a=k%mw+.5,b=k/mw+.5;
            text+=QString("   对应地图像元中心（近似） %1   %2, %3").arg(crs).arg(gt[0]+a*gt[1]+b*gt[2],0,'f',3).arg(gt[3]+a*gt[4]+b*gt[5],0,'f',3);
        }else text+="   无对应地图像元";
        status->setText(text);
    }
};
inline void clear(QTabWidget* tabs){
    if(tabs->count()<2||tabs->widget(1)->objectName()=="backscatterPage")return;
    auto page=tabs->widget(1);tabs->removeTab(1);page->deleteLater();
}
inline void open(QTabWidget* tabs,QStringList paths,std::function<void(QString)> select){
    if(paths.isEmpty())return;
    auto page=tabs->widget(1);
    if(!page||page->objectName()=="backscatterPage"){
        page=new QWidget;
        auto layout=new QVBoxLayout(page);layout->setContentsMargins(3,3,3,3);
        auto bar=new QHBoxLayout;layout->addLayout(bar);
        auto title=new QLabel;title->setObjectName("bandTitle");bar->addWidget(title,1);
        auto status=new QLabel;
        auto stack=tabs->window()->findChild<QStackedWidget*>("overviewStack");
        Eye* eye=nullptr;
        if(stack){
            eye=new Eye;stack->addWidget(eye);
            QObject::connect(page,&QObject::destroyed,eye,&QObject::deleteLater);
            QObject::connect(tabs,&QTabWidget::currentChanged,eye,[stack,eye](int i){stack->setCurrentWidget(i==1?static_cast<QWidget*>(eye):stack->widget(0));});
        }
        auto view=new View(status,eye);view->controls(bar);layout->addWidget(view,1);
        auto labels=new QLabel;labels->setObjectName("classes");labels->setWordWrap(true);
        layout->addWidget(labels);layout->addWidget(status);
        for(QString s:QStringList{"−","+","框选","1:1","全景"}){
            auto b=new QPushButton(s);bar->addWidget(b);
            if(s=="框选"){b->setCheckable(true);view->boxing=b;}
            else QObject::connect(b,&QPushButton::clicked,view,[view,s](){
                if(s=="1:1")view->one();else if(s=="全景")view->fit();else view->step(s=="+"?1.4:1/1.4);
            });
        }
        tabs->insertTab(1,page,"雷达 · 距离向 × 方位向（非北向上）");
    }
    tabs->setCurrentWidget(page);QString path=paths.first(),n=QFileInfo(path).fileName();
    page->findChild<QLabel*>("bandTitle")->setText(n);
    auto label=page->findChild<QLabel*>("classes");QString html;
    auto view=static_cast<View*>(page->findChild<QGraphicsView*>());
    view->load(path);
    for(auto item:view->classification().split("  ",Qt::SkipEmptyParts))
        html+="<span style='color:"+color(item.left(1).toInt()).name()+"'>■</span> "+item.toHtmlEscaped()+"　";
    const auto scale=view->nisarLegend();
    if(!scale.isEmpty())html=scale;
    label->setText(html);label->setVisible(!html.isEmpty());
    select(path);
}
}
