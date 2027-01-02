#pragma once
#include "services/Diagnostics/ProductAudit.h"
#include <QDialog>
#include <QListWidget>
#include <QTableWidget>
#include <QPlainTextEdit>
#include <QHeaderView>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
namespace audit75 {
class AuditDialog:public QDialog {
    QJsonObject result;
public:
    explicit AuditDialog(QWidget* parent):QDialog(parent){
        setWindowTitle("Sentinel-1 IW 双景 LOS 全流程审计");resize(990,730);
        auto layout=new QVBoxLayout(this);
        layout->addWidget(new QLabel("每次选择一对可信 SLC ZIP 或注释 XML、处理 QSAR 及基线报告。自动追踪上游。抽检通过不代表独立精度验收。"));
        auto bar=new QHBoxLayout;layout->addLayout(bar);
        auto add=new QPushButton("添加文件"),remove=new QPushButton("移除选中"),run=new QPushButton("开始审计"),save=new QPushButton("导出 JSON");
        for(auto b:{add,remove,run,save})bar->addWidget(b);
        save->setEnabled(false);
        auto files=new QListWidget;files->setSelectionMode(QAbstractItemView::ExtendedSelection);layout->addWidget(files,1);
        auto summary=new QLabel("请选择文件");layout->addWidget(summary);
        auto table=new QTableWidget(0,3);table->setHorizontalHeaderLabels({"阶段","状态","核验信息"});
        table->horizontalHeader()->setStretchLastSection(true);table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);layout->addWidget(table,3);
        auto details=new QPlainTextEdit;details->setReadOnly(true);layout->addWidget(details,2);
        auto reset=[=]{save->setEnabled(false);table->setRowCount(0);details->clear();summary->setText("待审计");result={};};
        connect(add,&QPushButton::clicked,this,[=]{
            for(auto f:QFileDialog::getOpenFileNames(this,"添加同一像对的输入与成果",{},"InSAR (*.zip *.safe *.xml *.qsar *.json);;全部 (*)"))
                if(files->findItems(f,Qt::MatchExactly).isEmpty()){files->addItem(f);reset();}
        });
        connect(remove,&QPushButton::clicked,this,[=]{for(auto i:files->selectedItems())delete i;reset();});
        connect(table,&QTableWidget::currentCellChanged,this,[=](int r,int,int,int){
            details->setPlainText(QString::fromUtf8(QJsonDocument(result["checks"].toArray().at(r).toObject()).toJson()));
        });
        auto watcher=new QFutureWatcher<QJsonObject>(this);
        connect(run,&QPushButton::clicked,this,[=]{
            QStringList paths;for(int i=0;i<files->count();++i)paths<<files->item(i)->text();
            if(paths.isEmpty())return;
            reset();summary->setText("正在读取报告和抽检栅格…");
            for(auto b:{add,remove,run})b->setEnabled(false);
            watcher->setFuture(QtConcurrent::run([paths]{return runAudit(paths);}));
        });
        connect(watcher,&QFutureWatcher<QJsonObject>::finished,this,[=]{
            for(auto b:{add,remove,run})b->setEnabled(true);
            try{result=watcher->result();}catch(...){summary->setText("审计异常中止");return;}
            summary->setText(result["status"].toString()+"   "+QString::fromUtf8(QJsonDocument(result["counts"].toObject()).toJson(QJsonDocument::Compact))+"   选择行查看详情");
            for(auto entry:result["checks"].toArray()){
                int r=table->rowCount();table->insertRow(r);int c=0;
                for(QString k:{"stage","status","detail"})table->setItem(r,c++,new QTableWidgetItem(entry.toObject()[k].toString()));
            }
            table->resizeColumnToContents(0);table->setCurrentCell(0,0);save->setEnabled(true);
        });
        connect(save,&QPushButton::clicked,this,[=]{
            auto path=QFileDialog::getSaveFileName(this,"另存审计报告","insar_audit.json","JSON (*.json)");
            if(path.isEmpty())return;
            if(QFileInfo::exists(path)){QMessageBox::warning(this,"导出","请使用新文件名以保护原始报告");return;}
            try{stage::save(path,result);}catch(...){QMessageBox::warning(this,"导出","报告写入失败");}
        });
    }
};
}
