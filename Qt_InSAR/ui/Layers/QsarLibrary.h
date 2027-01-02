#pragma once
#include "products/QsarCatalog.h"
#include "renderers/ProductDiagnostics.h"
#include "ui/Dialogs/QsarMaintenanceDialog.h"
#include <QDialog>
#include <QTabWidget>
#include <QListWidget>
#include <QFileDialog>
#include <QSettings>
#include <QLineEdit>
#include <QTreeWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QLabel>
#include <QBoxLayout>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace qsarCatalog {
inline QStringList choose(QWidget* parent){
    QDialog dlg(parent);
    dlg.resize(1120,740);dlg.setWindowTitle("QSAR 成果库");
    auto layout=new QVBoxLayout(&dlg);
    auto bar=new QHBoxLayout;layout->addLayout(bar);
    auto pick=new QPushButton("选择目录…"),refresh=new QPushButton("重新扫描"),cancel=new QPushButton("停止扫描");
    auto folder=new QLineEdit(QSettings().value("qsar/libraryRoot").toString());
    folder->setReadOnly(true);
    for(auto b:{pick,refresh,cancel})bar->addWidget(b);
    bar->addWidget(folder,1);
    auto search=new QLineEdit;search->setPlaceholderText("搜索类型、文件、极化、版本或源产品");
    layout->addWidget(search);
    auto tree=new QTreeWidget;tree->setHeaderLabels({"成果类型","清单","波段","文件检查","生成版本","生成时间","所在目录"});
    tree->setRootIsDecorated(false);tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree->setSortingEnabled(true);tree->sortByColumn(0,Qt::AscendingOrder);
    layout->addWidget(tree,3);
    auto details=new QPlainTextEdit;details->setReadOnly(true);auto tabs=new QTabWidget;
    auto links=new QListWidget;
    auto history=new QPlainTextEdit;history->setReadOnly(true);
    tabs->addTab(details,"成果详情");tabs->addTab(links,"关联成果");tabs->addTab(history,"处理历史");
    auto quality=new QPlainTextEdit;quality->setReadOnly(true);
    tabs->addTab(quality,"波段与质量");
    layout->addWidget(tabs,2);
    links->setToolTip("双击定位关联清单，清除当前搜索条件");
    auto bottom=new QHBoxLayout;layout->addLayout(bottom);
    auto status=new QLabel("选择目录后递归扫描，检查文件引用，不改写成果。");
    auto open=new QPushButton("打开所选成果"),close=new QPushButton("关闭");
    bottom->addWidget(status,1);bottom->addWidget(open);bottom->addWidget(close);
    open->setEnabled(false);cancel->setEnabled(false);refresh->setEnabled(!folder->text().isEmpty());
    Result result;Stop token;
    QFutureWatcher<Result> watcher;
    auto selected=[&]{
        QStringList files;
        for(auto row:tree->selectedItems()){
            const auto& e=result.items.at(row->data(0,Qt::UserRole).toInt());
            if(!row->isHidden()&&e.ready())files<<e.path;
        }
        return files;
    };
    auto filter=[&]{
        int shown=0,ready=0;
        for(int i=0;i<tree->topLevelItemCount();++i){
            auto row=tree->topLevelItem(i);
            const auto& e=result.items.at(row->data(0,Qt::UserRole).toInt());
            bool match=(e.label+e.version+e.details()+e.history.join(" ")).contains(search->text().trimmed(),Qt::CaseInsensitive);
            row->setHidden(!match);
            if(match){++shown;if(e.ready())++ready;}
        }
        status->setText(QString("显示 %1 项，引用齐全 %2 项。仅打开引用齐全项。").arg(shown).arg(ready)
            +(result.truncated?"已达 5000 项上限，请缩小目录。":""));
        open->setEnabled(!selected().isEmpty());
    };
    QObject::connect(search,&QLineEdit::textChanged,&dlg,filter);
    QObject::connect(tree,&QTreeWidget::itemSelectionChanged,&dlg,[&]{open->setEnabled(!selected().isEmpty());});
    auto updateQuality=[&]{
        quality->clear();
        auto row=tree->currentItem();
        if(!row || tabs->currentWidget()!=quality)return;
        const int index=row->data(0,Qt::UserRole).toInt();
        if(index<0||index>=result.items.size())return;
        quality->setPlainText(bandStyle::qualityText(platform7::readProduct(result.items.at(index).path)));
    };
    QObject::connect(tabs,&QTabWidget::currentChanged,&dlg,updateQuality);
    QObject::connect(tree,&QTreeWidget::currentItemChanged,&dlg,[&](QTreeWidgetItem* row){
        links->clear();details->clear();history->clear();updateQuality();
        tabs->setTabText(1,"关联成果");
        if(!row)return;
        const auto& e=result.items.at(row->data(0,Qt::UserRole).toInt());
        details->setPlainText(e.details());
        history->setPlainText(e.history.isEmpty()?QString("清单没有记录处理历史"):e.history.join("\n"));
        tabs->setTabText(1,QString("上游 %1  /  下游 %2").arg(e.upstream.size()).arg(e.downstream.size()));
        auto append=[&](QString role,int index){
            const auto& target=result.items.at(index);
            auto item=new QListWidgetItem(role+"  ·  "+target.label+"  ·  "+target.state()+"  ·  "+target.path,links);
            item->setData(Qt::UserRole,index);
            item->setToolTip(target.path);
        };
        for(int n:e.upstream)append("上游",n);
        for(int n:e.downstream)append("下游",n);
        links->addItems(e.unresolved);
        if(!links->count())links->addItem("本次扫描未发现关联成果");
    });
    QObject::connect(links,&QListWidget::itemDoubleClicked,&dlg,[&](QListWidgetItem* item){
        if(!item->data(Qt::UserRole).isValid())return;
        int id=item->data(Qt::UserRole).toInt();
        search->clear();
        for(int i=0;i<tree->topLevelItemCount();++i){
            auto row=tree->topLevelItem(i);
            if(row->data(0,Qt::UserRole).toInt()!=id)continue;
            tree->setCurrentItem(row,0,QItemSelectionModel::ClearAndSelect);
            tree->scrollToItem(row);break;
        }
    });
    QObject::connect(&watcher,&QFutureWatcher<Result>::finished,&dlg,[&]{
        pick->setEnabled(true);refresh->setEnabled(true);cancel->setEnabled(false);search->setEnabled(true);
        if(token->load()){status->setText("扫描已停止");return;}
        result=watcher.result();
        tree->setSortingEnabled(false);
        for(int i=0;i<result.items.size();++i){
            const auto& e=result.items[i];QFileInfo fi(e.path);
            auto row=new QTreeWidgetItem(QStringList{e.label,fi.fileName(),QString::number(e.bands.size()),e.state(),e.version,e.created,fi.absolutePath()});
            row->setData(0,Qt::UserRole,i);
            if(!e.ready())row->setForeground(3,QColor("#ac4400"));
            tree->addTopLevelItem(row);
        }
        tree->setSortingEnabled(true);
        for(int i=0;i<6;++i)tree->resizeColumnToContents(i);
        filter();
    });
    auto start=[&]{
        auto root=folder->text();
        if(root.isEmpty()||!QFileInfo(root).isDir()){status->setText("目录不可用，请重新选择");return;}
        tree->clear();details->clear();open->setEnabled(false);
        pick->setEnabled(false);refresh->setEnabled(false);search->setEnabled(false);cancel->setEnabled(true);
        status->setText("正在扫描 QSAR 清单…");token=std::make_shared<std::atomic_bool>(false);
        watcher.setFuture(QtConcurrent::run([root,flag=token]{return scan(root,flag);}));
    };
    auto maintain=[&](bool migrate){
        QStringList paths;
        for(auto row:tree->selectedItems())if(!row->isHidden())
            paths<<result.items.at(row->data(0,Qt::UserRole).toInt()).path;
        if(showMaintenance(&dlg,paths,migrate))start();
    };
    auto audit=new QPushButton("完整性检查"),repair=new QPushButton("修复路径…");
    bar->addWidget(audit);bar->addWidget(repair);
    QObject::connect(audit,&QPushButton::clicked,&dlg,[&]{maintain(false);});
    QObject::connect(repair,&QPushButton::clicked,&dlg,[&]{maintain(true);});
    QObject::connect(refresh,&QPushButton::clicked,&dlg,start);
    QObject::connect(pick,&QPushButton::clicked,&dlg,[&]{
        auto root=QFileDialog::getExistingDirectory(&dlg,"选择成果根目录",folder->text());
        if(root.isEmpty())return;
        folder->setText(root);QSettings().setValue("qsar/libraryRoot",root);start();
    });
    QObject::connect(cancel,&QPushButton::clicked,&dlg,[&]{if(token)token->store(true);});
    QObject::connect(close,&QPushButton::clicked,&dlg,&QDialog::reject);
    QObject::connect(open,&QPushButton::clicked,&dlg,&QDialog::accept);
    QObject::connect(tree,&QTreeWidget::itemDoubleClicked,&dlg,[&](QTreeWidgetItem* row){
        if(result.items.at(row->data(0,Qt::UserRole).toInt()).ready())dlg.accept();
    });
    bool accepted=dlg.exec()==QDialog::Accepted;
    if(token)token->store(true);
    auto files=accepted?selected():QStringList{};
    tabs->disconnect(&dlg);
    tree->disconnect(&dlg);
    return files;
}
}
