#pragma once
#include "algorithms/TerrainGrid.h"
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QComboBox>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QCheckBox>

namespace terrain {
inline QString describe(const QString& path,const Metadata& m,const TerrainProfile& p){
    QStringList lines;
    lines<<p.kind+"   "+QFileInfo(path).fileName()<<m.crs
        <<QStringLiteral("%1 × %2   %3   %4").arg(m.w).arg(m.h).arg(m.type,m.pixelConvention)
        <<QStringLiteral("像元间距（原坐标单位） %1 × %2").arg(std::hypot(m.gt[1],m.gt[4]),0,'g',10).arg(std::hypot(m.gt[2],m.gt[5]),0,'g',10)
        <<QStringLiteral("NoData  %1    Scale  %2    Offset  %3").arg(m.hasNoData?QString::number(m.noData):QStringLiteral("未声明")).arg(m.scale).arg(m.offset)
        <<QStringLiteral("文件垂直基准  %1 %2").arg(m.vertical.isEmpty()?QStringLiteral("未声明"):m.vertical,m.verticalCode)
        <<QStringLiteral("波段单位  %1").arg(m.unit.isEmpty()?QStringLiteral("未声明"):m.unit);
    if(p.ready())lines<<QStringLiteral("处理基准  %1   × %2 m").arg(p.datum).arg(p.metres,0,'g',10);
    if(!p.grid.isEmpty())lines<<QStringLiteral("改正格网  ")+p.grid;
    if(!p.source.isEmpty())lines<<p.source;
    return lines.join('\n');
}
inline bool configure(QWidget* parent,const QString& path,TerrainProfile& p,bool processing){
    if(path.isEmpty())return false;
    bool known=TerrainProfile::load(path,p);
    if(processing && known && p.ready())return true;
    Raster input;
    if(!input.open(path)){
        QMessageBox::warning(parent,QStringLiteral("地形数据"),QStringLiteral("需要有水平坐标系和仿射参数的单波段高程栅格。请检查文件和 PROJ 数据目录。\n")+path);
        return false;
    }
    const auto& m=input.m;
    if(!known){
        if(QFileInfo(path).baseName().contains("DSM",Qt::CaseInsensitive))p.kind="DSM";
        if(QFileInfo(path).completeBaseName().endsWith("_dtm",Qt::CaseInsensitive))p.kind="DTM";
        if(m.verticalCode=="5773")p.datum="EGM96";
        if(m.verticalCode=="3855")p.datum="EGM2008";
        if(m.verticalCode=="5737")p.datum="normal";
        if(m.vertical=="3D / ellipsoidal")p.datum="ellipsoid";
        if(m.unit.toLower().contains("ft") || m.unit.toLower().contains("foot") || m.unit.toLower().contains("feet"))
            p.metres=m.unit.contains("us",Qt::CaseInsensitive)?1200./3937.:.3048;
    }
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("DEM / DSM · 高程与显示设置"));
    auto f=new QFormLayout(&dlg);
    auto info=new QLabel(describe(path,m,TerrainProfile{}).section('\n',1));
    info->setTextFormat(Qt::PlainText);info->setWordWrap(true);info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    f->addRow(new QLabel(QFileInfo(path).fileName()));f->addRow(info);
    auto kind=new QComboBox;kind->addItems({"DEM","DSM","DTM"});kind->setCurrentText(p.kind);
    auto source=new QLineEdit(p.source);source->setPlaceholderText(QStringLiteral("来源、版本、采集时间（可选）"));
    f->addRow(QStringLiteral("产品类型"),kind);f->addRow(QStringLiteral("数据来源"),source);
    auto datum=new QComboBox;
    datum->addItem(QStringLiteral("未知 · 只显示"),"unknown");
    datum->addItem(QStringLiteral("WGS 84 椭球高（含已改正产品）"),"ellipsoid");
    datum->addItem(QStringLiteral("EGM96 正高 + N"),"EGM96");
    datum->addItem(QStringLiteral("EGM2008 正高 + N"),"EGM2008");
    datum->addItem(QStringLiteral("正常高 + 高程异常 ζ"),"normal");
    datum->setCurrentIndex(qMax(0,datum->findData(p.datum)));
    auto units=new QComboBox;
    units->addItems({QStringLiteral("米"),QStringLiteral("国际英尺"),QStringLiteral("美国测量英尺")});
    units->setCurrentIndex(p.metres==1?0:p.metres==.3048?1:2);
    f->addRow(QStringLiteral("输入高程单位"),units);f->addRow(QStringLiteral("输入高程基准"),datum);
    auto grid=new QLineEdit(p.grid);
    auto choose=new QPushButton(QStringLiteral("改正格网…"));f->addRow(choose,grid);
    QObject::connect(choose,&QPushButton::clicked,&dlg,[&](){
        auto file=QFileDialog::getOpenFileName(&dlg,QStringLiteral("选择与基准匹配的米制 N 或 ζ 格网"));
        if(!file.isEmpty())grid->setText(file);
    });
    auto enable=[&](int i){grid->setEnabled(i>=2);choose->setEnabled(i>=2);};
    enable(datum->currentIndex());
    QObject::connect(datum,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,[&](int i){grid->clear();enable(i);});
    auto note=new QLabel(QStringLiteral("计算统一为椭球高（米）。请核对来源、单位及改正格网符号。已改正的 ASF 产品请勿重复改正。原始文件不变。"));
    note->setWordWrap(true);f->addRow(note);
    auto fixed=new QCheckBox(QStringLiteral("固定地形色带范围（按原高程换算为米，取消则独立拉伸）"));
    fixed->setChecked(p.fixed);f->addRow(fixed);
    auto lo=new QDoubleSpinBox;auto hi=new QDoubleSpinBox;
    for(auto box:{lo,hi}){
        box->setRange(-12000,12000);box->setEnabled(p.fixed);
        QObject::connect(fixed,&QCheckBox::toggled,box,&QWidget::setEnabled);
    }
    lo->setValue(p.low);hi->setValue(p.high);f->addRow(QStringLiteral("最低 / 最高"),new QLabel(QStringLiteral("各图层采用相同上下限即可统一色带")));
    f->addRow(lo,hi);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    f->addRow(buttons);QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&](){
        p.kind=kind->currentText();p.datum=datum->currentData().toString();p.source=source->text().trimmed();
        p.metres=units->currentIndex()==0?1:units->currentIndex()==1?.3048:1200./3937.;
        p.grid=p.needsGrid()?grid->text().trimmed():QString();
        p.fixed=fixed->isChecked();p.low=lo->value();p.high=hi->value();
        auto warn=[&](QString msg){QMessageBox::warning(&dlg,QStringLiteral("地形设置"),msg);};
        if(p.fixed && p.low>=p.high)return warn(QStringLiteral("请检查色带上下限"));
        if(processing && p.datum=="unknown")return warn(QStringLiteral("请先确认高程单位和垂直基准，或取消本次计算"));
        if(p.datum!="unknown"){
            TerrainGrid test;
            if(!test.open(path,p))return warn(QStringLiteral("请检查基准及对应的单波段米制改正格网，不能使用 DEM 自身作为格网"));
        }
        if(!p.save(path))return warn(QStringLiteral("无法保存本机配置"));
        dlg.accept();
    });
    dlg.resize(560,510);
    return dlg.exec()==QDialog::Accepted;
}
}
