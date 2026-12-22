#pragma once
#include "algorithms/TerrainGrid.h"
#include <QScrollArea>
#include <QFormLayout>
#include <QLabel>

class TerrainMetadataPanel final : public QScrollArea {
public:
    QString layerId;
    explicit TerrainMetadataPanel(QWidget* parent):QScrollArea(parent){
        setWidgetResizable(true);setFrameShape(QFrame::NoFrame);display({},{},{},{});
    }
    void display(const QString& id,const QString& path,const terrain::Metadata& m,const TerrainProfile& p){
        layerId=id;
        auto body=new QWidget;
        auto layout=new QFormLayout(body);
        layout->setContentsMargins(6,6,6,6);
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto row=[&](QString name,QString value){
            auto text=new QLabel(value.isEmpty()?QStringLiteral("未声明"):value);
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
        section(QStringLiteral("地形产品"));
        row(QStringLiteral("文件"),QFileInfo(path).fileName());
        row(QStringLiteral("类型"),p.kind+" / "+m.type);
        row(QStringLiteral("数据来源"),p.source);
        row(QStringLiteral("宽 × 高"),QString("%1 × %2").arg(m.w).arg(m.h));
        row(QStringLiteral("无效值"),m.hasNoData?QString::number(m.noData,'g',12):QString());
        row(QStringLiteral("比例 / 偏移"),QString("%1 / %2").arg(m.scale).arg(m.offset));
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
        row(QStringLiteral("色带范围"),p.fixed?QString("%1 – %2 m").arg(p.low).arg(p.high):QStringLiteral("独立拉伸"));
        row(QStringLiteral("路径"),path);
        setWidget(body);
    }
};
