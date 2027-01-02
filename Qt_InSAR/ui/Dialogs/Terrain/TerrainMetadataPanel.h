#include "io/Terrain/TerrainProfileStore.h"
#pragma once
#include "algorithms/Terrain/TerrainGrid.h"
#include <QScrollArea>
#include "ui/Dialogs/Terrain/TerrainMetadataModel.h"
#include "ui/Dialogs/Terrain/TerrainStatsView.h"
#include <QToolButton>
#include <QClipboard>
#include <QApplication>
#include <QPlainTextEdit>
#include <QMenu>
#include <QScrollBar>
#include <QPushButton>
#include <QVBoxLayout>
#include "ui/Dialogs/Terrain/TerrainProducts.h"
#include <QFormLayout>
#include <QTextDocument>
#include <QLabel>

class TerrainMetadataPanel final : public QWidget {
public:
    terrain::TerrainProducts products;
    terrain::ApplyElevation applyElevation;
    terrain::ElevationChoices styles;
    QCache<QString,terrain::ElevationStats> statistics{32};
    QString layerId;
    QHash<QString,QString> loaded;
    QHash<QString,QString> captions;
    QJsonObject displayFor(const QString& path)const{
        if(loaded.value(layerId)!=path)return {};
        const auto style=styles.value(layerId);
        return style.key==terrain::ElevationStats::stamp(path)?style.json():QJsonObject{};
    }
    QSet<QString> pendingStyles;
    void forgetLayer(const QString& id){
        captions.remove(id);styles.remove(id);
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
            terrain::ProfileStore::load(it.value(),settings);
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
    explicit TerrainMetadataPanel(QWidget* parent):QWidget(parent){
        auto layout=new QVBoxLayout(this);
        layout->setContentsMargins(4,4,4,4);
        layout->setSpacing(4);
        safety=new QLabel;
        safety->setWordWrap(true);
        safety->setTextFormat(Qt::PlainText);
        safety->setObjectName("heightSafety");
        layout->addWidget(safety);
        search=new QLineEdit;
        search->setPlaceholderText("搜索分组、属性或值");
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        scroll=new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        layout->addWidget(scroll,1);
        connect(search,&QLineEdit::textChanged,this,[this]{filter();});
        display({},{},{},{});
    }
    QWidget* widget()const{return scroll->widget();}
    QString activeBand,activeIssues;
    QMap<QString,QString> activeBands;
    bool refreshProfile(const QString& path){
        if(layerId.isEmpty()||path.isEmpty()||QFileInfo(loaded.value(layerId))!=QFileInfo(path))return false;
        TerrainProfile saved;
        terrain::Raster input;
        if(!terrain::ProfileStore::load(path,saved)||!input.open(path)){
            safety->setText("无法重新读取地形配置，请重新打开产品核验");
            return false;
        }
        const auto info=terrain::TerrainReaderFactory::identify(path,input.m);
        display(layerId,path,input.m,saved,&info,activeBand,activeIssues,activeBands);
        return true;
    }
    void display(const QString& id,const QString& path,const terrain::Metadata& m,const TerrainProfile& p,
                 const terrain::Identification* known=nullptr,const QString& selectedBand={},
                 const QString& issues={},const QMap<QString,QString>& bands={}){
        activeBand=selectedBand;activeIssues=issues;activeBands=bands;
        layerId=id;
        sections.clear();
        auto body=new QWidget;
        auto layout=new QVBoxLayout(body);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(3);
        safety->setVisible(!path.isEmpty());
        search->setEnabled(!path.isEmpty());
        if(path.isEmpty()){
            safety->clear();search->clear();
            layout->addWidget(new QLabel("请选择 DEM / DSM 图层"));
            layout->addStretch();
            scroll->setWidget(body);return;
        }
        if(!id.isEmpty()&&pendingStyles.remove(QFileInfo(path).canonicalFilePath())){
            const auto saved=products.find(path);
            if(saved&&!saved->display.isEmpty()){
                auto choice=terrain::ElevationChoice::from(path,saved->display);
                if(applyElevation&&applyElevation(id,choice.applied))styles.insert(id,choice);
                else QMessageBox::warning(this,"地形产品","显示样式恢复失败，请重新统计并应用");
            }
        }
        terrain::TerrainMetadataModel model(path,m,p,known,products.find(path),selectedBand,issues,bands);
        if(!id.isEmpty()){loaded.insert(id,path);captions.insert(id,model.caption);}
        safety->setText(model.caption+"\n"+model.safety);
        safety->setStyleSheet(model.blocked?"background:#fce6e4;color:#8a2119;padding:6px;":
            !p.ready()||p.needsGrid()?"background:#fff3d8;color:#724500;padding:6px;":
            "background:#e5f0fa;color:#184870;padding:6px;");
        for(const auto& title:model.order){
            if(!model.groups.contains(title))continue;
            Section part;
            auto button=part.button=new QToolButton;
            button->setText(title);
            button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setStyleSheet("QToolButton{background:#e4edf5;color:#17456a;border:0;padding:5px;font-weight:bold;text-align:left} QToolButton:hover{background:#d3e6f6}");
            layout->addWidget(button);
            if(!expanded.contains(title))expanded[title]=title=="产品概览"||title=="高程基准"||title=="当前质量图层"||title=="高程来源与转换";
            connect(button,&QToolButton::clicked,this,[this,title]{
                auto& state=search->text().trimmed().isEmpty()?expanded:filtered;
                state[title]=!state.value(title,true);
                filter(false);
            });
            for(const auto& field:model.groups.value(title)){
                auto line=new QWidget;
                auto form=new QVBoxLayout(line);
                form->setContentsMargins(6,2,5,3);
                form->setSpacing(1);
                auto name=new QLabel(field.name);
                name->setTextFormat(Qt::PlainText);
                name->setStyleSheet("color:#566b80;");
                name->setWordWrap(true);
                form->addWidget(name);
                if(field.name.size()<=6 && field.value.size()<=9 && !field.value.contains('\n'))
                    form->setDirection(QBoxLayout::LeftToRight);
                auto value=new QLabel;
                value->setTextFormat(Qt::PlainText);
                value->setText(field.value);
                value->setWordWrap(true);
                value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
                value->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);
                value->setToolTip(Qt::convertFromPlainText(field.value)+"<br>右键复制或查看完整值");
                value->setContextMenuPolicy(Qt::CustomContextMenu);
                connect(value,&QLabel::customContextMenuRequested,value,[value,field](QPoint pt){
                    QMenu menu;
                    menu.addAction("复制完整值",[field]{QApplication::clipboard()->setText(field.value);});
                    menu.addAction("复制属性和值",[field]{QApplication::clipboard()->setText(field.name+"\t"+field.value);});
                    menu.addAction("查看完整值…",[field]{
                        QDialog dlg;
                        dlg.setWindowTitle(field.name);
                        auto box=new QVBoxLayout(&dlg);
                        auto text=new QPlainTextEdit;
                        text->setReadOnly(true);text->setPlainText(field.value);
                        box->addWidget(text);
                        auto copy=new QPushButton("复制完整值");
                        QObject::connect(copy,&QPushButton::clicked,[field]{QApplication::clipboard()->setText(field.value);});
                        box->addWidget(copy);
                        dlg.resize(520,240);dlg.exec();
                    });
                    menu.exec(value->mapToGlobal(pt));
                });
                form->addWidget(value);
                layout->addWidget(line);
                part.rows.append(Row{line,field.name+"\n"+field.value});
            }
            if(title=="高程统计与显示"){
                auto view=new terrain::TerrainStatsView(path,id,statistics,applyElevation,styles);
                layout->addWidget(view);
                part.rows.append(Row{view,"主高程 直方图 色带 拉伸 灰度 分层设色 最小 最大 均值 标准差 有效覆盖率 百分位 P2 P50 P98"});
            }
            sections.append(part);
        }
        empty=new QLabel("没有匹配的属性");
        layout->addWidget(empty);layout->addStretch();
        scroll->setWidget(body);
        filter();
    }
private:
    struct Row{QWidget* line;QString terms;};
    struct Section{QToolButton* button;QVector<Row> rows;};
    QVector<Section> sections;
    QMap<QString,bool> expanded,filtered;
    QLineEdit* search;
    QLabel *safety,*empty=nullptr;
    QScrollArea* scroll;
    void filter(bool reset=true){
        if(sections.isEmpty())return;
        if(reset){filtered.clear();scroll->verticalScrollBar()->setValue(0);}
        const auto query=search->text().trimmed();
        bool found=false;
        for(const auto& part:sections){
            const auto title=part.button->text();
            const bool open=query.isEmpty()?expanded.value(title):filtered.value(title,true);
            bool any=false;
            for(const auto& row:part.rows){
                const bool match=title.contains(query,Qt::CaseInsensitive)||row.terms.contains(query,Qt::CaseInsensitive);
                row.line->setVisible(open&&match);
                any|=match;
            }
            part.button->setVisible(any);
            part.button->setArrowType(open?Qt::DownArrow:Qt::RightArrow);
            found|=any;
        }
        empty->setVisible(!found);
    }
};
