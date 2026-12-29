#pragma once
#include "TerrainProductNode.h"
#include "GridReview.h"
#include "GeoidLibrary.h"
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QComboBox>
#include <QLineEdit>
#include <QFileDialog>
#include <QMessageBox>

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
inline bool configure(QWidget* parent,const QString& path,TerrainProfile& p,bool processing,bool restored=false,const QString& choice={}){
    if(path.isEmpty())return false;
    if(GeoidCatalog::reserved(path)||GeoidCatalog::identify(path)){
        QMessageBox::warning(parent,"格网资源库","这是大地水准面格网，请在格网资源库中登记，不能用作主高程。");
        return false;
    }
    if(TerrainProductNode::quality(path)){
        QMessageBox::warning(parent,QStringLiteral("辅助图层"),QStringLiteral("质量图层不能作为高程输入，请打开对应的主高程文件。"));
        return false;
    }
    bool known=restored || TerrainProfile::load(path,p);

    Raster input;
    if(!input.open(path)){
        QMessageBox::warning(parent,QStringLiteral("地形数据"),QStringLiteral("需要有水平坐标系和仿射参数的单波段高程栅格。请检查文件和 PROJ 数据目录。\n")+path);
        return false;
    }
    const auto& m=input.m;
    const auto id=TerrainReaderFactory::identify(path,m);
    if(!choice.isEmpty()){
        if(choice!="generic"&&!id.compatible.contains(choice))return false;
        p.userProduct=choice=="generic"?QString():choice;
        p.datum="unknown";p.grid.clear();p.metres=1;p.kind="DEM";
    }
    const auto& history=m.evidence;
    p.gridBlocked|=history.protectedHeight();
    if(!history.allows(p)||(p.gridBlocked&&!p.ready())){p.datum="unknown";p.grid.clear();}
    const bool conflict=history.conflict()||(id.candidate()&&!id.matched());
    if(id.reader=="ASF"&&(p.source.isEmpty()||p.source.trimmed()=="ASF "+history.family+" ·"))
        p.source="ASF "+history.family+(history.source.isEmpty()?QString():" · "+history.source);
    if(conflict && processing){
        QMessageBox::warning(parent,QStringLiteral("地形识别冲突"),(history.conflict()?history.history():id.errors.join("、"))+QStringLiteral("。请核实原始产品，本次计算已停止。"));
        return false;
    }
    if(processing && known && p.ready() && !p.needsGrid() && (!id.candidate()||id.matched()) && (!id.inferred() || (p.datum==id.model() && p.metres==1)))return true;
    if(id.inferred() && p.source.trimmed().isEmpty())p.source=id.title()+QStringLiteral("（规格推断）");
    if(!known){
        if(!conflict && QFileInfo(path).baseName().contains("DSM",Qt::CaseInsensitive))p.kind="DSM";
        if(QFileInfo(path).completeBaseName().endsWith("_dtm",Qt::CaseInsensitive))p.kind="DTM";
        if(m.verticalCode=="5773")p.datum="EGM96";
        if(m.verticalCode=="3855")p.datum="EGM2008";
        if(m.verticalCode=="5737")p.datum="normal";
        if(m.vertical=="3D / ellipsoidal")p.datum="ellipsoid";
        if(m.unit.toLower().contains("ft") || m.unit.toLower().contains("foot") || m.unit.toLower().contains("feet"))
            p.metres=m.unit.contains("us",Qt::CaseInsensitive)?1200./3937.:.3048;
    }
    if(conflict || (!known && (id.matched()||p.gridBlocked))){p.datum="unknown";p.grid.clear();}
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("DEM / DSM · 高程设置"));
    auto f=new QFormLayout(&dlg);
    auto info=new QLabel(describe(path,m,TerrainProfile{}).section('\n',1));
    info->setTextFormat(Qt::PlainText);info->setWordWrap(true);info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    f->addRow(new QLabel(QFileInfo(path).fileName()));f->addRow(info);
    if(id.candidate()){
        auto report=new QLabel;
        report->setTextFormat(Qt::PlainText);
        report->setWordWrap(true);
        if(id.reader=="ASF"){
            report->setText(id.title()+"\n原始 DEM  "+(history.source.isEmpty()?QStringLiteral("未声明"):history.source)+"\n"+history.history()+"\n"+history.notes.join("、"));
        }else if(conflict){
            report->setText(QStringLiteral("识别冲突，仅浏览 · ")+id.errors.join("、"));
            report->setStyleSheet("color:#9a3412;background:#fff3dc;padding:6px");
        }else{
            report->setText((id.status(p.userProduct)=="user"?TerrainReaderFactory::shortName(path,id,p.userProduct):id.title())+"\n"+id.confidence(p.userProduct)+(id.hints.isEmpty()?QString():"\n"+id.hints.join("、"))+(id.inferred()?QStringLiteral("\n%1 · 规范推断为 %2 正高（米），未验证处理历史。").arg(id.spec["surface"].toString(),id.model()):QStringLiteral("\n仅确认 HGT 结构，来源和高程基准待确认。"))+QStringLiteral("\n已核对 ")+id.passed.join("、"));
            report->setStyleSheet("color:#16466b;background:#eaf4fc;padding:6px");
        }
        f->addRow(report);
        if(!id.qualityLayers.isEmpty())f->addRow(new QLabel(QStringLiteral("MSK 掩膜  %1    STK 叠加次数  %2")
            .arg(id.qualityLayers["MSK"].toString(),id.qualityLayers["STK"].toString())));
    }
    if(restored){
        auto notice=new QLabel(QStringLiteral("来自 terrain.qsar。请核对文件声明、基准、单位和格网。确定将更新本机配置，取消则保持原设置。文件校验不代表格网模型已验证。"));
        notice->setWordWrap(true);f->addRow(notice);
        auto location=new QLabel(path);location->setTextFormat(Qt::PlainText);
        location->setWordWrap(true);f->addRow(QStringLiteral("引用栅格"),location);
    }
    auto kind=new QComboBox;kind->addItems({"DEM","DSM","DTM"});kind->setCurrentText(p.kind);
    auto source=new QLineEdit(p.source);source->setPlaceholderText(QStringLiteral("来源、版本、采集时间（可选）"));
    source->setCursorPosition(0);source->setToolTip(p.source);
    f->addRow(QStringLiteral("产品类型"),kind);f->addRow(QStringLiteral("数据来源"),source);
    auto datum=new QComboBox;
    datum->addItem(QStringLiteral("未知 · 只显示"),"unknown");
    datum->addItem(QStringLiteral("WGS 84 椭球高（含已改正产品）"),"ellipsoid");
    datum->addItem(QStringLiteral("EGM96 正高 + N"),"EGM96");
    datum->addItem(QStringLiteral("EGM2008 正高 + N"),"EGM2008");
    datum->addItem(QStringLiteral("正常高 + 高程异常 ζ"),"normal");
    if(p.gridBlocked||conflict)while(datum->count()>(conflict?1:2))datum->removeItem(datum->count()-1);
    datum->setCurrentIndex(qMax(0,datum->findData(p.datum)));
    auto units=new QComboBox;
    units->addItems({QStringLiteral("米"),QStringLiteral("国际英尺"),QStringLiteral("美国测量英尺")});
    units->setCurrentIndex(p.metres==1?0:p.metres==.3048?1:2);
    f->addRow(QStringLiteral("输入高程单位"),units);f->addRow(QStringLiteral("输入高程基准"),datum);
    auto grid=new QLineEdit(p.grid);
    auto choose=new QPushButton(QStringLiteral("改正格网…"));auto recent=new QPushButton("最近使用");
    auto line=new QHBoxLayout;line->addWidget(grid,1);line->addWidget(recent);f->addRow(choose,line);
    QObject::connect(recent,&QPushButton::clicked,&dlg,[&]{GridHistory::menu(recent,grid,datum->currentData().toString());});
    QObject::connect(choose,&QPushButton::clicked,&dlg,[&](){
        auto file=QFileDialog::getOpenFileName(&dlg,QStringLiteral("选择与基准匹配的米制 N 或 ζ 格网"));
        if(!file.isEmpty())grid->setText(file);
    });
    auto library=new QPushButton("格网资源库…");
    auto status=new QLabel;status->setWordWrap(true);
    f->addRow(library,status);
    auto match=[&]{
        auto model=datum->currentData().toString();
        bool available=!p.gridBlocked&&!conflict&&(model=="EGM96"||model=="EGM2008");
        library->setEnabled(available);status->clear();
        if(!available)return;
        if(!grid->text().isEmpty()){status->setText("保留已选格网，确定时复核");return;}
        auto file=geoidCheck(&dlg,[model]{return GeoidCatalog::match(model,false);});
        grid->setText(file);
        status->setText(file.isEmpty()?"无已核验资源，可手动选择格网":"已自动匹配 "+model+" 参考格网");
    };
    QObject::connect(grid,&QLineEdit::textChanged,&dlg,[&]{status->setText(grid->text().isEmpty()?"":"已选格网，确定时复核");});
    QObject::connect(library,&QPushButton::clicked,&dlg,[&]{GeoidLibrary lib(&dlg);lib.exec();match();});
    auto rule=new QLabel;rule->setWordWrap(true);f->addRow(rule);
    auto enable=[&](int i){
        recent->setEnabled(i>=2);grid->setEnabled(i>=2);choose->setEnabled(i>=2);
        const auto d=datum->currentData().toString();
        rule->setText(terrain::VerticalReference::name(d)+" · "+terrain::VerticalReference::rule(d)
            +(i>=2?QStringLiteral("。缺少模型或符号声明时须人工核对。"):QString()));
    };
    enable(datum->currentIndex());match();
    QObject::connect(datum,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,[&](int i){grid->clear();enable(i);match();});
    auto note=new QLabel(QStringLiteral("计算统一为椭球高（米）。请核对来源、单位及改正格网符号。已改正的 ASF 产品请勿重复改正。原始文件不变。"));
    note->setWordWrap(true);f->addRow(note);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    f->addRow(buttons);QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&](){
        p.kind=kind->currentText();p.datum=datum->currentData().toString();p.source=source->text().trimmed();
        p.metres=units->currentIndex()==0?1:units->currentIndex()==1?.3048:1200./3937.;
        p.grid=p.needsGrid()?grid->text().trimmed():QString();
        auto warn=[&](QString msg){QMessageBox::warning(&dlg,QStringLiteral("地形设置"),msg);};
        if(!history.allows(p))return warn(QStringLiteral("与当前高程声明或转换历史冲突"));
        if(p.datum!="unknown"){
            QString declared;
            if(m.verticalCode=="5773")declared="EGM96";
            if(m.verticalCode=="3855")declared="EGM2008";
            if(m.verticalCode=="5737")declared="normal";
            if(m.vertical=="3D / ellipsoidal")declared="ellipsoid";
            if(!declared.isEmpty() && declared!=p.datum)
                return warn(QStringLiteral("设置与文件垂直声明冲突，请复核或选择未知仅显示。"));
        }
        if(conflict && p.datum!="unknown")return warn(QStringLiteral("识别冲突，请保留未知仅显示"));
        if(id.inferred() && p.datum!="unknown" && (p.datum!=id.model() || p.metres!=1))
            return warn(QStringLiteral("与产品规范不一致，请复核来源。已转换的派生产品请使用独立名称导入。"));
        if(processing && p.datum=="unknown")return warn(QStringLiteral("请先确认高程单位和垂直基准，或取消本次计算"));
        if(p.datum!="unknown"){
            TerrainGrid test;
            bool valid=test.open(path,p);
            if(!valid&&!test.needsReview){
                if(test.coverage()["status"]=="disjoint")return warn(test.preview());
                return warn(test.issue.isEmpty()?QStringLiteral("请检查基准及单波段米制格网，不能使用 DEM 自身作为格网。"):test.issue);
            }
            if(p.needsGrid()){
                auto coverage=test.coverage();
                const bool complete=coverage["samples"].toInt()>0&&coverage["samples"]==coverage["usable"];
                if(!processing||test.needsReview||!complete||!known){
                    auto before=p.reviewKey();
                    GridReview review(&dlg,p,test);
                    if(review.exec()!=QDialog::Accepted)return;
                    if(before!=p.reviewKey())return warn("核验期间格网发生变化，请重新选择。");
                    if(test.needsReview)p.reviewedGrid=before;
                    if(!test.open(path,p))return warn("格网复核失败，请检查文件与模型。");
                }
            }
        }
        if(!p.userProduct.isEmpty() && p.kind!="DEM")return warn(QStringLiteral("指定的高程产品要求 DEM 类型"));
        if(!p.save(path))return warn(QStringLiteral("无法保存本机配置"));
        if(p.needsGrid())GridHistory::remember(p.datum,p.grid);
        dlg.accept();
    });
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    dlg.resize(660,id.candidate()?640:510);
    return dlg.exec()==QDialog::Accepted;
}
}
