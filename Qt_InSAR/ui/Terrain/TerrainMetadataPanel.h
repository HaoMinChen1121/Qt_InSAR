#pragma once
#include "algorithms/TerrainGrid.h"
#include <QScrollArea>
#include <QPushButton>
#include <QVBoxLayout>
#include "TerrainProducts.h"
#include <QFormLayout>
#include <QTextDocument>
#include <QLabel>

class TerrainMetadataPanel final : public QScrollArea {
public:
    terrain::TerrainProducts products;
    QString layerId;
    QHash<QString,QString> loaded;
    QHash<QString,QString> captions;
    void forgetLayer(const QString& id){
        captions.remove(id);
        const auto path=loaded.take(id);
        if(!loaded.values().contains(path))products.forget(path);
    }
    QString chooseTerrain(QWidget* parent){
        QDialog dialog(parent);
        dialog.setWindowTitle(QStringLiteral("当前地形产品"));
        auto layout=new QVBoxLayout(&dialog);
        auto list=new QListWidget;
        layout->addWidget(list);
        for(auto it=loaded.cbegin();it!=loaded.cend();++it){
            const auto product=products.find(it.value());
            TerrainProfile settings;
            TerrainProfile::load(it.value(),settings);
            auto item=new QListWidgetItem(settings.kind+"  ·  "+captions.value(it.key(),QFileInfo(it.value()).fileName())+
                "  ·  "+settings.datum+"\n"+it.value(),list);
            item->setToolTip(product?product->manifest:QStringLiteral("本机引用"));
            item->setData(Qt::UserRole,it.key());
            if(it.key()==layerId)list->setCurrentItem(item);
        }
        if(!list->count())layout->addWidget(new QLabel(QStringLiteral("请先导入高程栅格或打开地形产品")));
        auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
        buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
        layout->addWidget(buttons);
        connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        connect(list,&QListWidget::itemDoubleClicked,&dialog,&QDialog::accept);
        dialog.resize(630,360);
        if(dialog.exec()!=QDialog::Accepted || !list->currentItem())return {};
        return loaded.value(list->currentItem()->data(Qt::UserRole).toString());
    }
    explicit TerrainMetadataPanel(QWidget* parent):QScrollArea(parent){
        setWidgetResizable(true);setFrameShape(QFrame::NoFrame);display({},{},{},{});
    }
    void display(const QString& id,const QString& path,const terrain::Metadata& m,const TerrainProfile& p,const terrain::Identification* known=nullptr,const QString& selectedBand={},const QString& issues={}){
        layerId=id;
        if(!id.isEmpty()&&!path.isEmpty())loaded.insert(id,path);
        auto body=new QWidget;
        auto layout=new QFormLayout(body);
        layout->setContentsMargins(6,6,6,6);
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto row=[&](QString name,QString value){
            auto text=new QLabel(value.isEmpty()?QStringLiteral("未声明"):value);
            text->setToolTip(Qt::convertFromPlainText(value));
            text->setTextFormat(Qt::PlainText);text->setWordWrap(true);
            text->setTextInteractionFlags(Qt::TextSelectableByMouse);
            text->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
            layout->addRow(name,text);
        };
        auto section=[&](QString name){
            auto label=new QLabel(name);
            label->setStyleSheet("background:#e4edf5;color:#17456a;font-weight:bold;padding:5px;");
            layout->addRow(label);
        };
        if(path.isEmpty()){
            layout->addRow(new QLabel(QStringLiteral("请选择 DEM / DSM 图层")));
            setWidget(body);return;
        }
        if(!selectedBand.isEmpty()){
            section(QStringLiteral("当前质量图层"));
            row(QStringLiteral("选中图层"),selectedBand);
            row(QStringLiteral("用途"),QStringLiteral("仅供查看，以下为主高程属性"));
        }
        if(!issues.isEmpty())row(QStringLiteral("未关联"),issues);
        section(QStringLiteral("地形产品"));
        const auto info=known?*known:terrain::TerrainReaderFactory::identify(path,m);
        const auto caption=terrain::TerrainReaderFactory::shortName(path,info,p.userProduct);
        if(!id.isEmpty())captions.insert(id,caption);
        row(QStringLiteral("产品名称"),caption);
        row(QStringLiteral("文件"),QFileInfo(path).fileName());
        const auto product=products.find(path);
        if(product){
            row(QStringLiteral("产品 ID"),product->id);
            row(QStringLiteral("清单"),product->manifest);
            row(QStringLiteral("栅格 SHA-256"),product->digest);
            row(QStringLiteral("本机状态"),product->profile.json()==p.json()?QStringLiteral("已加载"):QStringLiteral("设置已改变，需另存"));
        }else row(QStringLiteral("清单"),QStringLiteral("本机栅格，尚未关联清单"));
        
        row(QStringLiteral("类型"),p.kind+" / "+m.type);
        row(QStringLiteral("数据来源"),p.source);
        row(QStringLiteral("宽 × 高"),QString("%1 × %2").arg(m.w).arg(m.h));
        row(QStringLiteral("无效值"),m.hasNoData?QString::number(m.noData,'g',12):QString());
        row(QStringLiteral("比例 / 偏移"),QString("%1 / %2").arg(m.scale).arg(m.offset));
        if(!m.evidence.family.isEmpty()||m.evidence.protectedHeight()||m.evidence.orthometric||m.evidence.bad||!m.evidence.source.isEmpty()){
            section(QStringLiteral("高程来源与转换"));
            row(QStringLiteral("原始 DEM"),m.evidence.source.isEmpty()?QStringLiteral("未声明"):m.evidence.source);
            row(QStringLiteral("处理历史"),m.evidence.history());
            for(auto it=m.evidence.details.constBegin();it!=m.evidence.details.constEnd();++it)
                row(it.key(),it.value().toString());
            row(QStringLiteral("改正格网"),p.gridBlocked||m.evidence.protectedHeight()||m.evidence.conflict()?"禁止叠加":"须核实");
            if(!m.evidence.notes.isEmpty())row(QStringLiteral("记录"),m.evidence.notes.join("、"));
        }
        if(info.candidate()){
            section(QStringLiteral("专业产品识别"));
            if(info.matched()){
                row(QStringLiteral("识别状态"),info.confidence(p.userProduct));
                if(!info.hints.isEmpty())row(QStringLiteral("目录线索"),info.hints.join("、"));
                if(!info.compatible.isEmpty())row(QStringLiteral("兼容规格"),info.compatible.join(" / "));
                if(info.status(p.userProduct)=="user"){
                    row(QStringLiteral("指定规格"),p.userProduct);
                    row(QStringLiteral("栅格结构"),info.spec["name"].toString());
                    row(QStringLiteral("来源核验"),QStringLiteral("缺少发行标识，用户指定不确认高程基准"));
                }else row(QStringLiteral("产品规格"),info.spec["name"].toString());
                row(QStringLiteral("组织 / 瓦片"),info.format+" / "+info.tile);
                row(QStringLiteral("规范来源"),info.reader=="Copernicus"?QStringLiteral("Copernicus · WorldDEM"):info.spec["provider"].toString("待确认"));
                row(QStringLiteral("标准地表"),(info.inferred()||info.reader=="ASF")?info.spec["surface"].toString():QStringLiteral("待确认"));
                row(QStringLiteral("规范高程"),info.reader=="HGT" && info.status(p.userProduct)=="user"?QStringLiteral("EGM96 正高（指定规格参考，文件基准未核实）"):m.evidence.completed?QStringLiteral("椭球高（日志）"):info.inferred()?QStringLiteral("%1 正高 · EPSG:%2 · 米（推断）").arg(info.model()).arg(info.spec["verticalEPSG"].toInt()):QStringLiteral("待确认"));
                row(QStringLiteral("识别依据"),info.passed.join("、"));
                if(info.reader!="ASF")row(QStringLiteral("处理历史"),QStringLiteral("第三方转换未核实"));
                if(!info.qualityLayers.isEmpty()){
                    row(QStringLiteral("MSK 质量掩膜"),info.qualityLayers["MSK"].toString());
                    row(QStringLiteral("STK 叠加次数"),info.qualityLayers["STK"].toString());
                }
                if(!info.assets.isEmpty())row(QStringLiteral("相关文件"),info.assets.join("\n"));
                if(info.inferred() && (p.kind!=info.spec["surface"].toString() || (p.datum!="unknown" && (p.datum!=info.model()||p.metres!=1))))
                    row(QStringLiteral("配置提醒"),QStringLiteral("本机配置与规范不同，请复核"));
            }else row(QStringLiteral("识别冲突"),info.errors.join("、"));
        }
        section(QStringLiteral("空间参考"));
        row(QStringLiteral("水平坐标系"),m.crs);
        row(QStringLiteral("像元约定"),m.pixelConvention);
        row(QStringLiteral("原点"),QString("%1, %2").arg(m.gt[0],0,'g',12).arg(m.gt[3],0,'g',12));
        row(QStringLiteral("像元间距"),QString("%1 × %2 %3").arg(std::hypot(m.gt[1],m.gt[4]),0,'g',10)
            .arg(std::hypot(m.gt[2],m.gt[5]),0,'g',10).arg(m.xyUnit));
        section(QStringLiteral("高程基准"));
        row(QStringLiteral("文件声明"),(m.vertical+" "+m.verticalCode).trimmed());
        row(QStringLiteral("波段单位"),m.unit);
        row(QStringLiteral("计算设置"),p.ready()?p.datum:QStringLiteral("未确认，仅显示"));
        row(QStringLiteral("输入单位"),p.metres==1?QStringLiteral("米"):p.metres==.3048?QStringLiteral("国际英尺"):QStringLiteral("美国测量英尺"));
        if(p.ready())row(QStringLiteral("转椭球高"),p.needsGrid()?p.json()["conversion"].toString():QStringLiteral("仅统一为米"));
        if(p.needsGrid())row(QStringLiteral("改正格网"),p.grid);
        row(QStringLiteral("路径"),path);
        row(QStringLiteral("旋转项 GT2 / GT4"),QString("%1 / %2").arg(m.gt[2]).arg(m.gt[4]));
        if(product){
            section(QStringLiteral("产品质量与历史"));
            row(QStringLiteral("原始垂直声明"),terrain::TerrainProduct::declaredDatum(product->reference));
            row(QStringLiteral("掩膜标志"),QString::number(product->quality.maskFlags));
            row(QStringLiteral("有效覆盖率"),QStringLiteral("未统计"));
            if(product->reference.epoch>0)row(QStringLiteral("坐标历元"),QString::number(product->reference.epoch,'g',12));
            if(product->conflict())row(QStringLiteral("基准警告"),QStringLiteral("设置与文件声明冲突，使用前请复核"));
            for(auto item:product->history){
                auto entry=item.toObject();
                row(entry["utc"].toString(),entry["event"].toString()+" · "+entry["software"].toString());
            }
        }
        if(p.needsGrid())row(QStringLiteral("格网状态"),QStringLiteral("未验证模型身份，请人工核实"));
        setWidget(body);
    }
};
