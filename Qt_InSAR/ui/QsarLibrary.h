#pragma once
#include "domain/QsarCatalog.h"
#include <QDialog>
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
    dlg.resize(1050,650);dlg.setWindowTitle("QSAR 成果库");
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
    auto details=new QPlainTextEdit;details->setReadOnly(true);layout->addWidget(details,1);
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
            bool match=(e.label+e.version+e.details()).contains(search->text().trimmed(),Qt::CaseInsensitive);
            row->setHidden(!match);
            if(match){++shown;if(e.ready())++ready;}
        }
        status->setText(QString("显示 %1 项，引用齐全 %2 项。仅打开引用齐全项。").arg(shown).arg(ready)
            +(result.truncated?"已达 5000 项上限，请缩小目录。":""));
        open->setEnabled(!selected().isEmpty());
    };
    QObject::connect(search,&QLineEdit::textChanged,&dlg,filter);
    QObject::connect(tree,&QTreeWidget::itemSelectionChanged,&dlg,[&]{open->setEnabled(!selected().isEmpty());});
    QObject::connect(tree,&QTreeWidget::currentItemChanged,&dlg,[&](QTreeWidgetItem* row){
        details->setPlainText(row?result.items.at(row->data(0,Qt::UserRole).toInt()).details():QString());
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
    tree->disconnect(&dlg);
    return files;
}
}
