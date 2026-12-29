#pragma once
#include "domain/terrain/GeoidCatalog.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <QtConcurrent/QtConcurrentRun>

namespace terrain {
template<class Job> auto geoidCheck(QWidget* parent,Job job)->decltype(job()){
    QProgressDialog wait("正在校验格网文件，请稍候…",QString(),0,0,parent);
    wait.setWindowTitle("大地水准面模型");
    wait.setWindowModality(Qt::ApplicationModal);
    wait.setCancelButton(nullptr);
    wait.setWindowFlag(Qt::WindowCloseButtonHint,false);
    QFutureWatcher<decltype(job())> watcher;
    QObject::connect(&watcher,&QFutureWatcherBase::finished,&wait,&QDialog::accept);
    watcher.setFuture(QtConcurrent::run(job));
    if(!watcher.isFinished())wait.exec();
    return watcher.result();
}

class GeoidLibrary : public QDialog {
    QTableWidget* table;
    QLabel* details;
    void describe(){
        int row=table->currentRow();if(row<0)return;
        auto& e=GeoidCatalog::entries().at(row);
        details->setText(QString("参考文件  %1\n来源  %2\nSHA-256  %3\n本机  %4")
            .arg(e.file,e.gtx?QString("本机 PROJ 参考样本"):e.url(),QString::fromLatin1(e.digest),GeoidCatalog::path(e)));
    }
    void reload(){
        int i=0;
        for(auto& e:GeoidCatalog::entries()){
            auto path=GeoidCatalog::path(e);
            QString state=path.isEmpty()?"未登记":!QFileInfo(path).isFile()?"文件缺失":
                GeoidCatalog::external(path)?"检测到外置文件":"已登记，使用前复核";
            int j=0;
            for(auto value:QStringList{e.model,e.model=="EGM96"?"5773":"3855",e.spacing,e.gtx?"GTX":"GeoTIFF",state})
                table->setItem(i,j++,new QTableWidgetItem(value));
            ++i;
        }
        describe();
    }
public:
    explicit GeoidLibrary(QWidget* parent):QDialog(parent){
        setWindowTitle("全球大地水准面格网资源库");
        auto layout=new QVBoxLayout(this);
        auto note=new QLabel("登记本地参考文件后，选择正高基准时自动匹配。EGM96 优先使用 GeoTIFF。移除登记保留文件和已有地形配置。");
        note->setWordWrap(true);layout->addWidget(note);
        table=new QTableWidget(3,5,this);
        table->setHorizontalHeaderLabels({"模型","垂直 EPSG","角间距","格式","登记状态"});
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        table->horizontalHeader()->setStretchLastSection(true);
        layout->addWidget(table);
        details=new QLabel;details->setTextFormat(Qt::PlainText);details->setWordWrap(true);
        details->setTextInteractionFlags(Qt::TextSelectableByMouse);layout->addWidget(details);
        connect(table,&QTableWidget::currentCellChanged,this,[this]{describe();});
        auto buttons=new QDialogButtonBox;
        auto add=buttons->addButton("登记格网…",QDialogButtonBox::ActionRole);
        auto verify=buttons->addButton("重新校验",QDialogButtonBox::ActionRole);
        auto remove=buttons->addButton("移除登记",QDialogButtonBox::ActionRole);
        auto done=buttons->addButton("关闭",QDialogButtonBox::AcceptRole);
        connect(done,&QPushButton::clicked,this,&QDialog::accept);
        connect(add,&QPushButton::clicked,this,[this]{
            auto files=QFileDialog::getOpenFileNames(this,"选择已解压的参考格网",{},"格网 (*.tif *.tiff *.gtx)");
            if(files.isEmpty())return;
            auto results=geoidCheck(this,[files]{
                QStringList rows;
                for(auto file:files){
                    auto ref=GeoidCatalog::identify(file);
                    QString status=!ref?"内容与内置参考版本不符":GeoidCatalog::external(file)?"存在外置文件，请使用干净副本":
                        GeoidCatalog::set(*ref,file)?ref->model+" 已登记":QString("登记失败");
                    rows<<QFileInfo(file).fileName()+" · "+status;
                }
                return rows;
            });
            reload();QMessageBox::information(this,"登记结果",results.join("\n"));
        });
        connect(verify,&QPushButton::clicked,this,[this]{
            auto states=geoidCheck(this,[]{
                QStringList result;
                for(auto& e:GeoidCatalog::entries()){
                    auto p=GeoidCatalog::path(e);
                    result<<(p.isEmpty()?"未登记":!QFileInfo(p).isFile()?"文件缺失":
                        GeoidCatalog::external(p)?"存在外置文件":GeoidCatalog::identify(p)==&e?"校验通过":"校验失败");
                }
                return result;
            });
            for(int i=0;i<states.size();++i)table->item(i,4)->setText(states[i]);
        });
        connect(remove,&QPushButton::clicked,this,[this]{
            const int i=table->currentRow();if(i<0)return;
            if(!GeoidCatalog::set(GeoidCatalog::entries()[i],{}))QMessageBox::warning(this,"资源库","无法更新本机登记");
            reload();
        });
        layout->addWidget(buttons);reload();table->setCurrentCell(0,0);resize(730,390);
    }
};
}
