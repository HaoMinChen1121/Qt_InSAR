#pragma once
#include <QPlainTextEdit>
#include "services/grd/BackscatterProduct.h"
#include "ui/RadarPreview.h"
#include "ui/LayerPanel.h"
#include "ui/GrdWorkbench.h"
#include <QDockWidget>
#include <QTreeWidget>
#include <QHeaderView>
#include <QDoubleSpinBox>
#include <QDesktopServices>
#include <QUrl>
#include "ui/SpeckleDialog.h"
#include "ui/RdPreflight.h"

namespace backscatter {
class Workspace:public QObject {
    LayerPanel* layers;
    QTabWidget* tabs;
    QDockWidget* dock;
    QWidget* page;
    QTreeWidget* info;
    QLabel *title,*chart,*status;
    radarPreview::View* view;
    QComboBox* mode;
    QDoubleSpinBox *low,*high;
    QPushButton *raw,*map,*filter,*rd;
    QMap<QString,Product> products;
    QMap<QString,QJsonObject> states;
    QString active;
    int index=0;
    QTemporaryDir cache;
    QMap<QString,QString> maps;
    QString dn;
    void warn(QString msg){QMessageBox::warning(tabs,"后向散射",msg);}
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
        field("显示",raw->isChecked()?"原始 DN":b.mask?"有效 1 / 无效 0":mode->currentText());
        if(!b.mask){
            field("宽 × 高",QString("%1 × %2").arg(b.data["width"].toInt()).arg(b.data["height"].toInt()));
            field("拉伸 dB",QString("%1 至 %2").arg(low->value()).arg(high->value()));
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
        group("源定标与质量");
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
        if(!b.mask){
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
        view->powerStyle(!original&&!b.mask,db,db?l:std::pow(10.,l/10),db?h:std::pow(10.,h/10));
        view->alignTo(active);view->load(original?dn:b.path);
        title->setText(p.caption+"   "+b.pol+" · "+(original?"原始 DN":b.caption)+"    |    原始地距格网 · 未地形校正");
        states[active]=QJsonObject{{"band",QFileInfo(b.path).fileName()},{"linear",!db},{"low",l},{"high",h}};
        metadata(p,b);
    }
    void select(QString path,int k){
        if(!products.contains(path)||k<0||k>=products[path].bands.size())return;
        if(active!=path||index!=k)view->setCrop({});
        active=path;index=k;dn.clear();
        const auto& b=products[path].bands[k];
        auto prev=states.value(path);auto stats=b.data["stats"].toObject();
        bool restore=prev["band"].toString()==QFileInfo(b.path).fileName();
        QSignalBlocker blocker(mode);
        mode->setCurrentIndex(prev["linear"].toBool()?1:0);
        raw->setChecked(false);
        for(QWidget* widget:QList<QWidget*>{raw,low,high,mode})widget->setEnabled(!b.mask);
        low->setValue(restore?prev["low"].toDouble():stats["dbP02Approx"].toDouble(-25));
        high->setValue(restore?prev["high"].toDouble():stats["dbP98Approx"].toDouble(0));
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
        bar->addWidget(new QLabel("拉伸范围（dB）"));
        low=new QDoubleSpinBox;high=new QDoubleSpinBox;
        for(auto spin:{low,high}){spin->setRange(-200,200);bar->addWidget(spin);}
        auto button=[&](QString text,auto callback){
            auto b=new QPushButton(text);bar->addWidget(b);connect(b,&QPushButton::clicked,this,callback);return b;
        };
        button("应用",[this]{render();});
        button("P2–P98",[this]{if(!active.isEmpty()){states[active].remove("band");select(active,index);}});
        button("全景",[this]{view->fit();});button("1:1",[this]{view->one();});
        raw=button("对照原始 DN",[this]{compare();});raw->setCheckable(true);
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
