#include "io/Terrain/TerrainProfileStore.h"
#pragma once
#include "algorithms/Terrain/TerrainGrid.h"
#include "ui/Dialogs/Terrain/TerrainProductNode.h"
#include "ui/Dialogs/Terrain/GridReview.h"
#include "ui/Dialogs/Terrain/GeoidLibrary.h"
#include <QDialog>
#include <QScrollArea>
#include <QGroupBox>
#include <QTimer>
#include <QScreen>
#include <QGuiApplication>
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
inline bool configure(QWidget* parent,const QString& path,TerrainProfile& result,bool processing,bool restored=false,const QString& choice={}){
    TerrainProfile p=result;
    if(path.isEmpty())return false;
    if(GeoidCatalog::reserved(path)||GeoidCatalog::identify(path)){
        QMessageBox::warning(parent,"格网资源库","这是大地水准面格网，请在格网资源库中登记，不能用作主高程。");
        return false;
    }
    if(TerrainProductNode::quality(path)){
        QMessageBox::warning(parent,QStringLiteral("辅助图层"),QStringLiteral("质量图层不能作为高程输入，请打开对应的主高程文件。"));
        return false;
    }
    bool known=restored || terrain::ProfileStore::load(path,p);

    if(!known)p=TerrainProfile{};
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
    const auto decision=VerticalDecision::resolve(m,id);
    const bool conflict=!decision.problem.isEmpty();
    if(id.reader=="ASF"&&(p.source.isEmpty()||p.source.trimmed()=="ASF "+history.family+" ·"))
        p.source="ASF "+history.family+(history.source.isEmpty()?QString():" · "+history.source);
    if(conflict && processing){
        QMessageBox::warning(parent,QStringLiteral("地形识别冲突"),decision.problem+QStringLiteral("。请核实原始产品，本次计算已停止。"));
        return false;
    }
    if(processing && known && decision.accepts(p) && p.ready() && !p.needsGrid() && (!id.candidate()||id.matched()) && (!id.inferred() || (p.datum==id.model() && p.metres==1))){result=p;return true;}
    if(id.inferred() && p.source.trimmed().isEmpty())p.source=id.title()+QStringLiteral("（规格推断）");
    if(!known){
        if(!conflict && QFileInfo(path).baseName().contains("DSM",Qt::CaseInsensitive))p.kind="DSM";
        if(QFileInfo(path).completeBaseName().endsWith("_dtm",Qt::CaseInsensitive))p.kind="DTM";
        if(id.inferred())p.kind=id.spec["surface"].toString(p.kind);
        p.datum=decision.delivery;
        if(m.unit.toLower().contains("ft") || m.unit.toLower().contains("foot") || m.unit.toLower().contains("feet"))
            p.metres=m.unit.contains("us",Qt::CaseInsensitive)?1200./3937.:.3048;
    }
    if(conflict || !decision.accepts(p)){p.datum="unknown";p.grid.clear();}
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("DEM / DSM · 高程设置"));
    auto outer=new QVBoxLayout(&dlg);
    auto scroll=new QScrollArea;scroll->setWidgetResizable(true);
    auto content=new QWidget;auto stack=new QVBoxLayout(content);
    scroll->setWidget(content);outer->addWidget(scroll);
    auto group=[&](const QString& title){
        auto box=new QGroupBox(title);stack->addWidget(box);
        auto form=new QFormLayout(box);form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        return form;
    };
    auto f=group("产品与识别依据");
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
    f=group("高程基准与单位");
    f->addRow("原始基准",new QLabel(VerticalReference::name(decision.original)));
    f->addRow("交付判定",new QLabel(VerticalReference::name(decision.delivery)));
    f->addRow("计算基准",new QLabel("WGS 84 椭球高（米）"));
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
    f=group("改正格网与资源来源");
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
    auto restore=new QPushButton("恢复推荐格网");
    auto actions=new QHBoxLayout;
    actions->addWidget(restore);actions->addWidget(status,1);
    f->addRow(library,actions);
    auto evidence=new QLabel(conflict?decision.problem:decision.delivery=="unknown"?QStringLiteral("无可靠推荐，请核实交付基准"):
        decision.basis+" · "+VerticalReference::name(decision.delivery));
    evidence->setWordWrap(true);f->addRow("判定依据",evidence);
    QObject::connect(restore,&QPushButton::clicked,&dlg,[&]{
        const auto model=datum->currentData().toString();
        const auto file=geoidCheck(&dlg,[model]{return GeoidCatalog::match(model,false);});
        if(file.isEmpty()){status->setText("未找到已核验的推荐格网，保留原配置");return;}
        TerrainProfile proposed=p;
        proposed.datum=model;proposed.grid=file;
        proposed.metres=units->currentIndex()==0?1:units->currentIndex()==1?.3048:1200./3937.;
        proposed.reviewedGrid.clear();
        const auto prior=grid->text().trimmed();
        const auto preview=geoidCheck(&dlg,[path,proposed,prior]()->QString{
            TerrainGrid next;
            if(!next.open(path,proposed))return {};
            QString message=QFileInfo(proposed.grid).fileName()+"\n"+next.preview();
            if(!prior.isEmpty()&&prior!=proposed.grid){
                auto old=proposed;old.grid=prior;
                TerrainGrid current;
                if(current.open(path,old)||current.needsReview){
                    auto a=current.coverage()["example"].toObject(),b=next.coverage()["example"].toObject();
                    if(!a.isEmpty()&&a["row1"]==b["row1"]&&a["column1"]==b["column1"])
                        message+=QStringLiteral("\n该点原椭球高 %1 米，变化 %2 米").arg(a["ellipsoidM"].toDouble(),0,'f',3)
                            .arg(b["ellipsoidM"].toDouble()-a["ellipsoidM"].toDouble(),0,'f',3);
                }
            }
            return message;
        });
        if(preview.isEmpty()){status->setText("推荐格网预检未通过，保留原配置");return;}
        QMessageBox confirm(QMessageBox::Question,"恢复推荐格网",preview,QMessageBox::Ok|QMessageBox::Cancel,&dlg);
        confirm.button(QMessageBox::Ok)->setText("使用推荐格网");
        confirm.button(QMessageBox::Cancel)->setText("取消");
        confirm.setDefaultButton(QMessageBox::Cancel);
        if(confirm.exec()!=QMessageBox::Ok)return;
        grid->setText(file);status->setText("已恢复 "+model+" 参考格网，确定时复核");
    });
    auto match=[&]{
        auto model=datum->currentData().toString();
        bool available=!p.gridBlocked&&!conflict&&(model=="EGM96"||model=="EGM2008");
        restore->setEnabled(available);library->setEnabled(available);status->clear();
        if(!available)return;
        if(!grid->text().isEmpty()){
            const auto selected=grid->text();
            const auto current=geoidCheck(&dlg,[selected]()->QString{
                auto ref=GeoidCatalog::identify(selected);
                if(ref&&!GeoidCatalog::external(selected))return ref->model+" 参考格网";
                return QFileInfo::exists(selected)?QStringLiteral("自定义或待核验"):QStringLiteral("文件缺失");
            });
            status->setText("当前使用 "+current+"，保留原路径。推荐 "+model+" 参考格网");
            return;
        }
        auto file=geoidCheck(&dlg,[model]{return GeoidCatalog::match(model,false);});
        grid->setText(file);
        status->setText(file.isEmpty()?"未登记可用资源，请选择格网或改为未知仅显示":"已自动匹配 "+model+" 参考格网");
    };
    QObject::connect(grid,&QLineEdit::textChanged,&dlg,[&]{status->setText(grid->text().isEmpty()?"":"已选格网，确定时复核");});
    QObject::connect(library,&QPushButton::clicked,&dlg,[&]{GeoidLibrary lib(&dlg);lib.exec();match();});
    f=group("转换预览与计算安全");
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
    auto previewLabel=new QLabel;
    previewLabel->setWordWrap(true);previewLabel->setTextFormat(Qt::PlainText);
    previewLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    f->addRow(previewLabel);stack->addStretch();
    auto timer=new QTimer(&dlg);timer->setSingleShot(true);
    int revision=0;
    auto updatePreview=[&]{
        ++revision;grid->setToolTip(grid->text());timer->start(320);
        previewLabel->setText("正在检查当前配置…");
    };
    QObject::connect(timer,&QTimer::timeout,&dlg,[&]{
        auto snapshot=p;
        snapshot.datum=datum->currentData().toString();
        snapshot.metres=units->currentIndex()==0?1:units->currentIndex()==1?.3048:1200./3937.;
        snapshot.grid=snapshot.needsGrid()?grid->text().trimmed():QString();
        if(!snapshot.ready()||!decision.accepts(snapshot)){
            previewLabel->setText(snapshot.datum=="unknown"?"仅显示，未指定输入高程基准":"配置不完整或与交付声明冲突，请核对单位、基准和格网");return;
        }
        auto watcher=new QFutureWatcher<QString>(&dlg);
        QObject::connect(watcher,&QFutureWatcherBase::finished,&dlg,[&,watcher,request=revision]{
            if(request==revision)previewLabel->setText(watcher->result());
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run([snapshot,path]()->QString{
            TerrainGrid sample;
            bool ok=sample.open(path,snapshot);
            if(!ok&&!sample.needsReview)return "核验失败  "+(sample.issue.isEmpty()?QStringLiteral("请检查源文件及格网"):sample.issue);
            QString label=ok?"初检通过，计算前复核":"需要人工核对格网模型与方向";
            if(!snapshot.needsGrid())return label+" · 仅统一为米，禁止叠加改正";
            auto ref=GeoidCatalog::identify(snapshot.grid);
            if(ref)label+=" · "+ref->model+"  "+ref->spacing+"  SHA-256 "+QString::fromLatin1(ref->digest.left(12))+"…";
            else label+=" · 自定义格网";
            return label+"\n"+sample.preview();
        }));
    });
    QObject::connect(grid,&QLineEdit::textChanged,&dlg,updatePreview);
    for(auto box:{units,datum})QObject::connect(box,QOverload<int>::of(&QComboBox::currentIndexChanged),&dlg,updatePreview);
    updatePreview();
    auto reset=buttons->addButton("恢复打开时设置",QDialogButtonBox::ResetRole);
    QObject::connect(reset,&QPushButton::clicked,&dlg,[&,initial=p,initialGrid=grid->text()]{
        p=initial;kind->setCurrentText(p.kind);source->setText(p.source);
        units->setCurrentIndex(p.metres==1?0:p.metres==.3048?1:2);
        datum->setCurrentIndex(qMax(0,datum->findData(p.datum)));grid->setText(initialGrid);match();updatePreview();
    });
    outer->addWidget(buttons);QObject::connect(buttons,&QDialogButtonBox::rejected,&dlg,&QDialog::reject);
    QObject::connect(buttons,&QDialogButtonBox::accepted,&dlg,[&](){
        p.kind=kind->currentText();p.datum=datum->currentData().toString();p.source=source->text().trimmed();
        p.metres=units->currentIndex()==0?1:units->currentIndex()==1?.3048:1200./3937.;
        p.grid=p.needsGrid()?grid->text().trimmed():QString();
        auto warn=[&](QString msg){QMessageBox::warning(&dlg,QStringLiteral("地形设置"),msg);};
        if(!history.allows(p))return warn(QStringLiteral("与当前高程声明或转换历史冲突"));
        if(!decision.accepts(p))return warn("与交付基准、产品规范或单位冲突，请核实来源。");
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
        if(!terrain::ProfileStore::save(path,p))return warn(QStringLiteral("无法保存本机配置"));
        if(p.needsGrid())GridHistory::remember(p.datum,p.grid);
        dlg.accept();
    });
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    dlg.resize(QSize(755,815).boundedTo(QGuiApplication::primaryScreen()->availableGeometry().size()*0.9));
    if(dlg.exec()!=QDialog::Accepted)return false;
    result=p;return true;
}
}
