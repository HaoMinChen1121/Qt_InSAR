#pragma once
#include "renderers/SarChannelStats.h"
#include <QSlider>
#include <QDialogButtonBox>
#include <QProgressDialog>
#include <QSaveFile>
#include "renderers/SarDisplayExport.h"
#include <QPlainTextEdit>
#include "services/grd/BackscatterProduct.h"
#include "ui/Radar/RadarPreview.h"
#include "ui/Layers/LayerPanel.h"
#include "ui/Map/GrdWorkbench.h"
#include <QDockWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QDoubleSpinBox>
#include <QDesktopServices>
#include <QUrl>
#include "ui/Dialogs/SpeckleDialog.h"
#include "ui/Dialogs/RdPreflight.h"

namespace backscatter {
class Workspace:public QObject {
    LayerPanel* layers;
    QTabWidget* tabs;
    QDockWidget* dock;
    QWidget* page;
    QTreeWidget* info;
    QLabel *title,*chart,*status;
    radarPreview::View* view;
    QComboBox *mode,*direction,*style;
    QSlider* split;
    QLabel* north;
    QDoubleSpinBox *gammaSpin,*ratioMin,*ratioMax;
    QString gridStatus;
    sarDisplay::Orientation axes;
    void orient(){
        bool automatic=direction->currentIndex()==0;
        view->orient(automatic?axes:sarDisplay::Orientation{});
        north->setText(!axes.known?"北向未知 · 原始行列":automatic?"北 ↑ 近似":axes.y<0?"北 ↓ 近似":"北 ↑ 近似");
        if(!active.isEmpty())states[active]["native"]=!automatic;
    }
    QDoubleSpinBox *low,*high;
    QPushButton *raw,*map,*filter,*rd;
    QMap<QString,Product> products;
    QMap<QString,QJsonObject> states;
    QString active;
    int index=0;
    QTemporaryDir cache;
    QMap<QString,QString> maps;
    QString dn;
    void saveStyle(){
        if(active.isEmpty())return;
        auto path=QFileDialog::getSaveFileName(page,"同目录另存显示清单",QFileInfo(active).dir().filePath("display.qsar"),"QSAR (*.qsar)");
        if(path.isEmpty())return;
        if(QFileInfo(path).exists()||QFileInfo(path).dir().canonicalPath()!=QFileInfo(active).dir().canonicalPath()){
            warn("请选择产品目录下尚未使用的新文件名，以保持相对引用");return;
        }
        auto root=products[active].metadata;
        root["display671"]=states[active];
        QSaveFile file(path);
        auto bytes=QJsonDocument(root).toJson();
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())warn("清单写入失败");
    }
    void exportColor(){
        if(active.isEmpty()||view->recipe.mode!=1){warn("请先应用 RGB 组合");return;}
        auto path=QFileDialog::getSaveFileName(page,"导出全景显示影像（未地形校正）","SAR_color.tif","GeoTIFF (*.tif)");
        if(path.isEmpty())return;
        auto stop=std::make_shared<std::atomic_bool>(false);
        QProgressDialog busy("正在生成全景 RGB 和金字塔…","取消",0,0,page);
        busy.setWindowModality(Qt::ApplicationModal);
        QFutureWatcher<QString> task;
        connect(&busy,&QProgressDialog::canceled,&task,[stop]{stop->store(true);});
        connect(&task,&QFutureWatcher<QString>::finished,&busy,&QDialog::accept);
        task.setFuture(QtConcurrent::run([s=view->recipe,path,stop]{return sarDisplay::exportRgb(s,path,stop);}));
        if(!task.isFinished())busy.exec();
        if(!task.isFinished())stop->store(true);
        auto err=task.result();
        if(!err.isEmpty())warn(err);
        else QMessageBox::information(page,"显示影像已导出",path);
    }
    void warn(QString msg){QMessageBox::warning(tabs,"后向散射",msg);}
    sarDisplay::Cancel statsToken;
    QJsonObject samples;
    QString sampleKey;
    void ranges(bool automatic){
        if(active.isEmpty()||!view->recipe.mode)return;
        auto s=view->recipe;
        QStringList keys{"VV dB","VH dB","VV/VH dB","VV−VH 线性"};
        QDialog dlg(page);dlg.setWindowTitle("双极化显示范围");
        QGridLayout grid(&dlg);
        auto reset=new QPushButton("联合抽样 P2–P98");
        grid.addWidget(reset,4,0);
        QDoubleSpinBox boxes[4][2];
        double initial[4][2]={{s.a.low,s.a.high},{s.b.low,s.b.high},{s.ratioLow,s.ratioHigh},
            {s.diffHigh>s.diffLow?s.diffLow:-std::pow(10.,s.b.high/10),s.diffHigh>s.diffLow?s.diffHigh:std::pow(10.,s.a.high/10)}};
        for(int i=0;i<4;++i){
            grid.addWidget(new QLabel(keys[i]),i,0);
            for(int j=0;j<2;++j){
                auto& spin=boxes[i][j];spin.setDecimals(i==3?8:2);spin.setRange(i==3?-1e9:-100,i==3?1e9:100);
                spin.setValue(initial[i][j]);grid.addWidget(&spin,i,j+1);
            }
        }
        auto fill=[&]{
            if(samples.isEmpty()){warn("联合抽样尚未完成，请稍后重试");return false;}
            for(int i=0;i<4;++i){
                auto t=samples[keys[i]].toObject();
                if(t["hi"].toDouble()>t["lo"].toDouble()){
                    boxes[i][0].setValue(t["lo"].toDouble());boxes[i][1].setValue(t["hi"].toDouble());
                }
            }
            return true;
        };
        QDialogButtonBox buttons(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        grid.addWidget(&buttons,4,1,1,2);
        connect(reset,&QPushButton::clicked,&dlg,fill);
        connect(&buttons,&QDialogButtonBox::accepted,&dlg,&QDialog::accept);
        connect(&buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
        if(automatic?!fill():dlg.exec()!=QDialog::Accepted)return;
        QJsonObject limits;
        for(int i=0;i<4;++i){
            double l=boxes[i][0].value(),h=boxes[i][1].value();
            if(!(l<h)){warn(keys[i]+" 上限必须大于下限");return;}
            limits[keys[i]]=QJsonArray{l,h};
        }
        auto& band=products[active].bands[index];
        states[active]["ranges"]=limits;
        int selected=band.pol=="VV"?0:1;
        low->setValue(boxes[selected][0].value());high->setValue(boxes[selected][1].value());
        ratioMin->setValue(boxes[2][0].value());ratioMax->setValue(boxes[2][1].value());
        render();
    }
    void sampleChannels(){
        if(!view->recipe.mode||active.isEmpty()){
            if(statsToken)statsToken->store(true);
            statsToken.reset();return;
        }
        auto recipe=view->recipe;
        auto id=sarDisplay::fingerprint(recipe);
        if(id==sampleKey&&!samples.isEmpty())return;
        if(statsToken&&sampleKey==id)return;
        if(statsToken)statsToken->store(true);
        sampleKey=id;samples={};
        auto token=statsToken=std::make_shared<std::atomic_bool>(false);
        auto job=new QFutureWatcher<QJsonObject>(this);
        connect(job,&QFutureWatcher<QJsonObject>::finished,this,[this,job,token]{
            job->deleteLater();
            if(token!=statsToken||active.isEmpty())return;
            statsToken.reset();samples=job->result();
            metadata(products[active],products[active].bands[index]);
        });
        job->setFuture(QtConcurrent::run([recipe,token]{return sarDisplay::channels(recipe,token);}));
    }
    void channelPanel(){
        chart->clear();
        if(samples.isEmpty()){chart->setText(statsToken?"联合抽样中…":"联合抽样失败");return;}
        int m=view->recipe.mode;
        QStringList names;
        if(m==1||m==4)names<<"VV dB"<<"VH dB";
        if(m==1||m==2)names<<"VV/VH dB";
        if(m==3)names<<"VV−VH 线性";
        QPixmap px(300,85*names.size());px.fill(QColor("#eef4fa"));QPainter pen(&px);
        int i=0;
        for(auto name:names){
            auto st=samples[name].toObject();int y=i*85;
            auto section=new QTreeWidgetItem(info,{name+" · 全景联合抽样"});section->setFirstColumnSpanned(true);
            section->setBackground(0,QColor("#dcecf6"));section->setExpanded(true);
            for(auto item:QStringList{"有效样本|count","最小|min","最大|max","均值|mean","标准差|std","下限 P2|lo","上限 P98|hi"}){
                auto val=st[item.section('|',1)];
                new QTreeWidgetItem(section,{item.section('|',0,0),val.isDouble()?QString::number(val.toDouble(),'g',7):QString("—")});
            }
            auto bins=st["bins"].toArray();int peak=1;for(auto n:bins)peak=qMax(peak,n.toInt());
            pen.setPen(QColor("#23405a"));pen.drawText(5,y+16,name+(bins.isEmpty()?" 无有效样本":QString("   %1 ～ %2").arg(st["lo"].toDouble(),0,'g',4).arg(st["hi"].toDouble(),0,'g',4)));
            pen.setPen(QColor(i==0?"#b95243":i==1?"#228264":"#376fb1"));
            for(int j=0;j<bins.size();++j)if(bins[j].toInt())pen.drawLine(5+j,y+76,5+j,y+76-55*bins[j].toInt()/peak);
            ++i;
        }
        pen.end();chart->setPixmap(px);
    }
    void metadata(const Product& p,const Band& b){
        info->clear();
        QTreeWidgetItem* section=nullptr;
        auto group=[&](QString label,bool open=true){
            section=new QTreeWidgetItem(info,{label});
            section->setFirstColumnSpanned(true);section->setBackground(0,QColor("#dcecf6"));
            section->setExpanded(open);
        };
        auto field=[&](QString key,QString value){
            auto i=new QTreeWidgetItem(section,{key,value});i->setToolTip(1,value);
        };
        auto root=p.metadata;
        group("产品概览");
        field("产品",p.caption);field("波段",b.pol+" · "+b.caption);
        field("原始产品",root["sourceMaster"].toString());field("IPF",root["ipf"].toString());
        field("成果版本",root["softwareVersion"].toString());field("生成时间",root["created"].toString());
        field("空间参考","原始地距格网，未地形校正");
        field("双极化格网",gridStatus);
        field("合成模式",style->currentText());
        field("统计对象",view->recipe.mode?style->currentText():b.pol+" · "+b.caption);
        field("显示",view->recipe.mode==3?"线性差":raw->isChecked()?"原始 DN":b.mask?"有效 1 / 无效 0":mode->currentText());
        if(!b.mask){
            field("宽 × 高",QString("%1 × %2").arg(b.data["width"].toInt()).arg(b.data["height"].toInt()));
            if(!view->recipe.mode)field("拉伸 dB",QString("%1 至 %2").arg(low->value()).arg(high->value()));
            if(b.caption=="Gamma⁰")field("定标类型","Gamma LUT，未做辐射地形平坦化");
        }
        auto f=root["speckle"].toObject();
        if(!f.isEmpty()){
            group("相干斑滤波");field("算法",f["method"].toString());field("窗口",QString::number(f["window"].toInt()));
            if(f["method"].toString().contains("Lee"))field("配置视数",QString::number(f["looks"].toDouble()));
            if(f["method"]=="Enhanced Lee"||f["method"]=="Frost")field("阻尼",QString::number(f["damping"].toDouble()));
            field("滤波覆盖率",QString::number(f["coverage"].toDouble()*100,'f',4)+"%");
            field("输入",f["parent"].toString());
        }
        group("源定标与质量 · "+b.pol,!view->recipe.mode);
        field("边界阈值 DN",QString::number(root["edgeThresholdDN"].toInt()));
        for(auto item:root["reports"].toArray()){
            auto r=item.toObject();if(r["polarization"]!=b.pol)continue;
            field("输入已去噪",r["inputThermal"].toString());field("本次扣除噪声",r["subtracted"].toBool()?"是":"否");
            field("噪声模型",r["noiseModel"].toString());
            field("有效覆盖率",QString::number(100*r["coverage"].toDouble(),'f',4)+"%");
            for(auto pair:QStringList{"有效像元|valid","无效或零值|zeroOrNoData","边界剔除|edge","噪声未覆盖|noNoiseCoverage","非正功率|nonPositive","定位点数|gcps"})
                field(pair.section('|',0,0),r[pair.section('|',1)].toVariant().toString());
        }
        chart->clear();
        if(view->recipe.mode)channelPanel();
        else if(!b.mask){
            auto stats=b.data["stats"].toObject();
            for(auto key:{"stats","dbStats"}){
                group(QString(key)=="stats"?"线性功率统计":"dB 统计",mode->currentIndex()==(QString(key)=="stats"?1:0));
                auto s=b.data[key].toObject();
                for(auto pair:QStringList{"最小|min","最大|max","均值|mean","标准差|stddev"})
                    field(pair.section('|',0,0),s[pair.section('|',1)].toVariant().toString());
            }
            auto bins=stats["dbHistogram"].toArray();
            QPixmap px(330,82);px.fill(QColor("#eef4fa"));QPainter pen(&px);
            double maxBin=1;for(auto n:bins)maxBin=qMax(maxBin,n.toDouble());
            pen.setPen(QColor("#236583"));
            for(int k=0;k<bins.size();++k){int x=k*330/bins.size();pen.drawLine(x,60,x,60-int(58*bins[k].toDouble()/maxBin));}
            pen.drawText(4,78,"−90 dB                功率直方图                +30 dB");pen.end();chart->setPixmap(px);
        }
        group("来源与文件",false);field("原始路径",root["sourcePath"].toString());
        field("数据",b.path);field("清单",p.manifest);
    }
    void render(){
        if(active.isEmpty())return;
        const auto& p=products[active];const auto& b=p.bands[index];
        bool db=mode->currentIndex()==0;
        double l=low->value(),h=high->value();
        if(!b.mask&&l>=h){warn("拉伸上限必须大于下限");return;}
        bool original=raw->isChecked()&&!dn.isEmpty();
        view->boxing->setEnabled(!original&&!b.mask);
        if(original||b.mask)view->setCrop({});
        map->setEnabled(!original);rd->setEnabled(!original&&!b.mask);filter->setEnabled(!original&&!b.mask&&!p.metadata.contains("speckle"));
        sarDisplay::Recipe s;
        auto source=[&](const Band& band){
            sarDisplay::Source a;a.path=band.path;
            for(auto m:p.bands)if(m.mask&&m.pol==band.pol)a.mask=m.path;
            auto stats=band.data["stats"].toObject();
            a.low=stats["dbP02Approx"].toDouble(-30);a.high=stats["dbP98Approx"].toDouble(-5);
            if(a.low>=a.high){a.low=-30;a.high=-5;}
            return a;
        };
        s.a=source(b);s.gamma=gammaSpin->value();
        s.ratioLow=ratioMin->value();s.ratioHigh=ratioMax->value();
        auto first=sarDisplay::openDisplay(b.path);
        axes=sarDisplay::Orientation::from(first.get());
        if(!axes.known)for(auto m:p.bands)if(!m.mask&&m.pol==b.pol){
            axes=sarDisplay::Orientation::from(sarDisplay::openDisplay(m.path).get());
            if(axes.known)break;
        }
        orient();
        sarDisplay::BandCollection collection;
        for(const auto& m:p.bands)
            collection.bands.append(sarDisplay::BandDescriptor{m.path,m.pol,m.caption+"|"+m.data["subSwath"].toString(),
                {m.data["width"].toInt(),m.data["height"].toInt()},
                m.mask?sarDisplay::Quantity::Mask:sarDisplay::Quantity::Power});
        int peer=collection.peer(index);
        gridStatus="无可配对波段";
        if(!original&&peer>=0){
            const auto& m=p.bands[peer];
            auto second=sarDisplay::openDisplay(m.path);
            auto check=sarDisplay::compareGrid(first.get(),second.get());
            gridStatus=sarDisplay::gridText(check);
            if(check==sarDisplay::GridMatch::Exact)s.b=source(m);
        }
        style->setToolTip(gridStatus);
        bool dual=!s.b.path.isEmpty();
        style->setEnabled(dual);
        if(!dual)style->setCurrentIndex(0);
        s.mode=style->currentIndex();
        if(s.mode&&s.ratioLow>=s.ratioHigh){warn("比值上限必须大于下限");return;}
        if(s.mode){db=true;QSignalBlocker lock(mode);mode->setCurrentIndex(0);}
        mode->setEnabled(!s.mode&&!original&&!b.mask);
        s.db=db;s.a.low=db?l:std::pow(10.,l/10);s.a.high=db?h:std::pow(10.,h/10);
        if(s.mode&&b.pol=="VH")std::swap(s.a,s.b);
        auto limits=states[active]["ranges"].toObject();
        if(s.mode){
            auto other=limits[b.pol=="VV"?"VH dB":"VV dB"].toArray();
            if(other.size()==2&&other[1].toDouble()>other[0].toDouble()){
                auto& dst=b.pol=="VV"?s.b:s.a;
                dst.low=other[0].toDouble();dst.high=other[1].toDouble();
            }
            limits[b.pol+" dB"]=QJsonArray{l,h};
            auto diff=limits["VV−VH 线性"].toArray();
            if(diff.size()==2){s.diffLow=diff[0].toDouble();s.diffHigh=diff[1].toDouble();}
            // Processing and approximate map preview operate on scalar bands only.
            map->setEnabled(false);filter->setEnabled(false);rd->setEnabled(false);
            raw->setEnabled(false);
        }else raw->setEnabled(!b.mask);
        split->setEnabled(s.mode==4);
        dock->findChild<QPushButton*>("channelRanges")->setEnabled(s.mode!=0);
        if(!original&&!b.mask&&!s.mode)s.linkedDn=dn;
        if(original){s.linkedPower=s.a;s.measurement=true;s.a.path=dn;s.a.mask.clear();s.a.low=10;s.a.high=55;s.db=true;}
        view->recipe=s;
        view->powerStyle(!b.mask,db,db?l:std::pow(10.,l/10),db?h:std::pow(10.,h/10));
        view->alignTo(active);view->load(original?dn:b.path);
        title->setText(p.caption+"   "+b.pol+" · "+(original?"原始 DN":b.caption)+"    |    原始地距格网 · 未地形校正");
        if(s.mode)title->setText(p.caption+" · "+b.caption+" · "+style->currentText()+" · 未地形校正");
        states[active]=QJsonObject{{"ranges",limits},{"quantity",b.caption},{"native",direction->currentIndex()==1},{"style",s.mode},{"gamma",s.gamma},{"ratioLo",s.ratioLow},{"ratioHi",s.ratioHigh},{"split",split->value()},{"band",QFileInfo(b.path).fileName()},{"linear",!db},{"low",l},{"high",h}};
        sampleChannels();metadata(p,b);
    }
    void select(QString path,int k){
        if(!products.contains(path)||k<0||k>=products[path].bands.size())return;
        if(active!=path||index!=k)view->setCrop({});
        active=path;index=k;dn.clear();
        const auto& b=products[path].bands[k];
        auto prev=states.value(path);auto stats=b.data["stats"].toObject();
        direction->setCurrentIndex(prev["native"].toBool()?1:0);
        style->setCurrentIndex(qBound(0,prev["style"].toInt(),4));
        gammaSpin->setValue(prev["gamma"].toDouble(1));
        ratioMin->setValue(prev["ratioLo"].toDouble(-5));ratioMax->setValue(prev["ratioHi"].toDouble(20));
        split->setValue(prev["split"].toInt(50));
        if(prev["quantity"].toString()!=b.caption){prev.remove("ranges");states[path].remove("ranges");}
        bool restore=prev["band"].toString()==QFileInfo(b.path).fileName();
        QSignalBlocker blocker(mode);
        mode->setCurrentIndex(prev["linear"].toBool()?1:0);
        raw->setChecked(false);
        for(QWidget* widget:QList<QWidget*>{raw,low,high,mode})widget->setEnabled(!b.mask);
        low->setValue(restore?prev["low"].toDouble():stats["dbP02Approx"].toDouble(-25));
        high->setValue(restore?prev["high"].toDouble():stats["dbP98Approx"].toDouble(0));
        auto selected=prev["ranges"].toObject()[b.pol+" dB"].toArray();
        if(!restore&&style->currentIndex()&&selected.size()==2){low->setValue(selected[0].toDouble());high->setValue(selected[1].toDouble());}
        if(low->value()>=high->value()){low->setValue(-30);high->setValue(0);}
        if(tabs->indexOf(page)<0)tabs->addTab(page,"后向散射");
        tabs->setCurrentWidget(page);dock->show();dock->raise();render();
    }
    void compare(){
        if(active.isEmpty())return;
        if(raw->isChecked()&&dn.isEmpty()){
            const auto& p=products[active];const auto& b=p.bands[index];
            auto f=QFileDialog::getOpenFileName(page,"选择同景同极化原始 measurement",{},"TIFF (*.tiff *.tif)");
            raw->setChecked(false);if(f.isEmpty())return;
            QString stem;
            for(auto item:p.metadata["reports"].toArray()){
                auto r=item.toObject();if(r["polarization"]==b.pol)stem=QFileInfo(r["annotation"].toString()).completeBaseName();
            }
            auto ds=radarPreview::read(f);
            if(stem.isEmpty()||QFileInfo(f).completeBaseName()!=stem||!ds||ds->GetRasterCount()!=1||
                ds->GetRasterBand(1)->GetRasterDataType()!=GDT_UInt16||
                ds->GetRasterXSize()!=b.data["width"].toInt()||ds->GetRasterYSize()!=b.data["height"].toInt()){
                warn("请核对极化、文件名、尺寸与 UInt16 类型");return;
            }
            auto result=radarPreview::read(b.path);
            if(!sarDisplay::aligned(ds.get(),result.get())){
                warn("原始 DN 与成果定位格网未通过核验，无法联动");return;
            }
            dn=f;raw->setChecked(true);
        }
        render();
    }
public:
    std::function<void(QString,QString)> showMap;
    std::function<void(grdrd::Request&)> terrainForPlan;
    Workspace(LayerPanel* l,QTabWidget* t,QDockWidget* d):QObject(l),layers(l),tabs(t),dock(d){
        page=new QWidget(t);page->hide();page->setObjectName("backscatterPage");
        auto layout=new QVBoxLayout(page);auto bar=new QHBoxLayout;
        auto top=new QHBoxLayout;layout->addLayout(top);
        title=new QLabel;title->setTextFormat(Qt::PlainText);top->addWidget(title);layout->addLayout(bar);
        status=new QLabel;status->setTextFormat(Qt::PlainText);
        view=new radarPreview::View(status,nullptr);
        view->boxing=new QPushButton("框选裁剪");view->boxing->setCheckable(true);
        auto clearCrop=new QPushButton("清除选区");clearCrop->setEnabled(false);
        auto sizeLabel=new QLabel;
        top->addWidget(view->boxing);top->addWidget(clearCrop);top->addWidget(sizeLabel);top->addStretch();
        view->boxing->setToolTip("在原始地距图上按住左键拖框，再点击地形校正预检");
        view->onCrop=[this,clearCrop,sizeLabel](QRect r){
            view->boxing->setChecked(false);clearCrop->setEnabled(r.isValid());
            sizeLabel->setText(r.isValid()?QString("列 %1　行 %2　%3 × %4　仅校正框内").arg(r.x()+1).arg(r.y()+1).arg(r.width()).arg(r.height()):QString());
        };
        connect(clearCrop,&QPushButton::clicked,this,[this]{view->setCrop({});});
        layout->addWidget(view,1);layout->addWidget(status);
        mode=new QComboBox;mode->addItems({"dB","线性功率"});bar->addWidget(mode);
        auto row=new QHBoxLayout;layout->insertLayout(2,row);
        direction=new QComboBox;direction->setObjectName("sarDirection");
        direction->addItems({"北向近似","原始方向"});row->addWidget(direction);
        north=new QLabel;row->addWidget(north);
        connect(direction,QOverload<int>::of(&QComboBox::activated),this,[this]{orient();});
        style=new QComboBox;style->setObjectName("sarStyle");
        style->addItems({"单波段","RGB · VV / VH / 比值","VV/VH (dB)","VV−VH (线性)","卷帘 · VV | VH"});
        row->addWidget(style);
        style->setToolTip("同一清单、同量纲的 VV 和 VH 可合成。切回单波段执行滤波、地图预览和地形校正。");

        connect(style,QOverload<int>::of(&QComboBox::activated),this,[this]{render();});
        row->addWidget(new QLabel("比值 dB"));
        ratioMin=new QDoubleSpinBox;ratioMax=new QDoubleSpinBox;
        for(auto spin:{ratioMin,ratioMax}){spin->setRange(-100,100);row->addWidget(spin);}
        row->addWidget(new QLabel("Gamma"));
        gammaSpin=new QDoubleSpinBox;gammaSpin->setRange(.1,5);gammaSpin->setSingleStep(.1);row->addWidget(gammaSpin);
        auto save=new QPushButton("另存显示 QSAR");row->addWidget(save);
        connect(save,&QPushButton::clicked,this,[this]{saveStyle();});
        auto output=new QPushButton("导出 RGB");row->addWidget(output);
        connect(output,&QPushButton::clicked,this,[this]{exportColor();});
        split=new QSlider(Qt::Horizontal);split->setRange(0,100);split->setValue(50);row->addWidget(split);
        connect(split,&QSlider::valueChanged,this,[this](int v){
            view->swipe=v;view->viewport()->update();if(!active.isEmpty())states[active]["split"]=v;
        });
        bar->addWidget(new QLabel("拉伸范围（dB）"));
        low=new QDoubleSpinBox;high=new QDoubleSpinBox;
        for(auto spin:{low,high}){spin->setRange(-200,200);bar->addWidget(spin);}
        low->setToolTip("当前树选中波段的范围，另一极化采用自身 P2–P98");
        auto button=[&](QString text,auto callback){
            auto b=new QPushButton(text);bar->addWidget(b);connect(b,&QPushButton::clicked,this,callback);return b;
        };
        button("应用",[this]{render();});
        button("P2–P98",[this]{if(view->recipe.mode){ranges(true);return;}if(!active.isEmpty()){states[active].remove("band");select(active,index);}});
        button("全景",[this]{view->fit();});button("1:1",[this]{view->one();});
        raw=button("对照原始 DN",[this]{compare();});raw->setCheckable(true);raw->setToolTip("选择同景 measurement，切回单波段成果后悬停可同时查询 DN 和功率");
        map=button("地图预览（近似）",[this]{
            if(active.isEmpty()||!showMap)return;
            try{
                grd::require(cache.isValid(),"无法创建预览缓存");
                const auto& b=products[active].bands[index];
                if(!maps.contains(b.path))maps[b.path]=mapPreview(b,cache.path());
                showMap(maps[b.path],b.pol+" "+b.caption+" · 近似定位，未地形校正");
            }catch(const std::exception& e){warn(QString::fromUtf8(e.what()));}
        });
        filter=button("相干斑滤波",[this]{
            if(active.isEmpty())return;
            auto p=products.value(active);
            auto file=speckle::dialog(page,p,p.bands[index]);
            if(!file.isEmpty())open(file);
        });
        rd=button("地形校正预检",[this]{
            if(active.isEmpty())return;
            const auto& p=products[active];
            grdrd::Request req;
            if(view->boxing->isChecked()){QMessageBox::information(view,"框选裁剪","请先在影像内按住左键拖框，或取消框选模式");return;}
            req.crop=view->crop;req.manifest=p.manifest;req.bandPath=p.bands[index].path;
            req.source=p.metadata["sourcePath"].toString();
            if(terrainForPlan)terrainForPlan(req);
            grdrd::dialog(page,req);
        });
        button("快速预览",[this]{if(!active.isEmpty())grd::preview(page,active);});bar->addStretch();
        connect(mode,&QComboBox::currentTextChanged,this,[this]{render();});
        auto body=new QWidget;auto side=new QVBoxLayout(body);dock->setWidget(body);
        info=new QTreeWidget;info->setColumnCount(2);info->setHeaderLabels({"属性","值"});
        info->setIndentation(12);info->setAlternatingRowColors(true);info->setWordWrap(true);
        info->header()->setSectionResizeMode(0,QHeaderView::ResizeToContents);
        chart=new QLabel;side->addWidget(info);side->addWidget(chart);
        auto adjust=new QPushButton("多通道拉伸…");adjust->setObjectName("channelRanges");side->addWidget(adjust);
        connect(adjust,&QPushButton::clicked,this,[this]{ranges(false);});
        auto report=new QPushButton("查看成果质量报告");side->addWidget(report);
        connect(report,&QPushButton::clicked,this,[this]{
            if(active.isEmpty())return;
            QDialog dialog(page);dialog.setWindowTitle("成果质量报告");QVBoxLayout box(&dialog);
            QPlainTextEdit text;text.setReadOnly(true);box.addWidget(&text);
            auto data=products[active].metadata;
            data.remove("bands");text.setPlainText(QString::fromUtf8(QJsonDocument(data).toJson()));
            dialog.resize(680,480);dialog.exec();
        });
        connect(layers,&LayerPanel::backscatterSelected,this,[this](QString p,int i){select(p,i);});
        connect(layers,&LayerPanel::backscatterFocus,this,[this]{
            if(!active.isEmpty()){tabs->setCurrentWidget(page);dock->show();dock->raise();}
        });
        connect(layers,&LayerPanel::backscatterQuick,this,[this](QString p){grd::preview(page,p);});
        connect(layers,&LayerPanel::backscatterRemoved,this,[this](QString path){
            products.remove(path);states.remove(path);
            if(active!=path)return;
            if(statsToken)statsToken->store(true);statsToken.reset();
            active.clear();tabs->removeTab(tabs->indexOf(page));dock->hide();info->clear();chart->clear();
            view->setCrop({});view->releaseBand();dn.clear();
        });
        connect(tabs,&QTabWidget::currentChanged,this,[this](int){
            if(tabs->currentWidget()==page&&!active.isEmpty()){dock->show();dock->raise();}
        });
    }
    void open(QString file,QJsonObject restored={}){
        try{
            auto p=Product::read(file);products[p.manifest]=p;
            if(restored.isEmpty()&&!states.contains(p.manifest))restored=p.metadata["display671"].toObject();
            if(!restored.isEmpty())states[p.manifest]=restored;
            int i=0;
            for(int k=0;k<p.bands.size();++k)if(QFileInfo(p.bands[k].path).fileName()==states.value(p.manifest)["band"].toString())i=k;
            layers->addBackscatter(p,i);
        }catch(const std::exception& e){warn(QString::fromUtf8(e.what()));}
    }
    QJsonArray save(QDir base)const{
        QJsonArray refs;
        for(auto it=states.cbegin();it!=states.cend();++it){
            auto s=it.value();s["file"]=base.relativeFilePath(it.key());s["active"]=active==it.key();refs.append(s);
        }
        return refs;
    }
    void restore(QDir base,QJsonArray refs){
        QStringList missing;
        for(bool current:{false,true})for(auto item:refs){
            auto s=item.toObject();if(s["active"].toBool()!=current)continue;
            QString path=base.absoluteFilePath(s["file"].toString());
            if(path.endsWith(".qsar",Qt::CaseInsensitive)&&QFileInfo(path).isFile())open(path,s);
            else missing<<path;
        }
        if(!missing.isEmpty())warn("工程引用缺失或无效\n"+missing.join("\n"));
    }
};
}
