#include <QtCore>
#include <QApplication>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QFileDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPlainTextEdit>
#include "Experiment.h"
#include <thread>
using namespace experiment;
int main(int argc,char** argv){
    std::atomic_bool stop{false};
    if(argc==10){
        QCoreApplication app(argc,argv);
        auto a=app.arguments();
        try{
            qInfo().noquote()<<run({a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8].toDouble(),a[9]=="MCF"},stop);
            return 0;
        }catch(std::exception& e){qCritical()<<e.what();return 1;}
    }
    QApplication app(argc,argv);
    QWidget win;
    win.setWindowTitle("S1UnwrapTest  |  V6.4.4  ·  DEFO");
    auto layout=new QGridLayout(&win);
    QStringList names={"缠绕相位 (rad)","相干性 coherence","有效区 (1 有效)","水体掩膜 (1 陆地，可选)","ASF 解缠相位 (可选)","输出目录","SNAPHU 程序"};
    QLineEdit* field[7];
    for(int i=0;i<7;i++){
        field[i]=new QLineEdit;
        auto pick=new QPushButton("浏览");
        layout->addWidget(new QLabel(names[i]),i,0);layout->addWidget(field[i],i,1);layout->addWidget(pick,i,2);
        QObject::connect(pick,&QPushButton::clicked,[&,i]{
            auto path=i==5?QFileDialog::getExistingDirectory(&win):QFileDialog::getOpenFileName(&win,names[i]);
            if(path.isEmpty())return;
            field[i]->setText(path);
            if(!i&&path.endsWith("_wrapped_phase.tif")){
                auto prefix=path.left(path.size()-18);
                field[1]->setText(prefix+"_coherence.tif");
                field[2]->setText(prefix+"_validity.tif");
            }
        });
    }
    field[6]->setText(app.applicationDirPath()+"/snaphu.exe");
    auto threshold=new QDoubleSpinBox;threshold->setRange(0,1);threshold->setSingleStep(.05);threshold->setValue(.6);
    auto method=new QComboBox;method->addItems({"MST","MCF (CS2 非商业)"});
    layout->addWidget(new QLabel("相干阈值 / 初始化"),7,0);layout->addWidget(threshold,7,1);layout->addWidget(method,7,2);
    auto go=new QPushButton("运行并对照");auto cancel=new QPushButton("取消");
    auto log=new QPlainTextEdit;log->setReadOnly(true);
    layout->addWidget(go,8,1);layout->addWidget(cancel,8,2);layout->addWidget(log,9,0,1,3);
    std::thread job;
    QObject::connect(cancel,&QPushButton::clicked,[&]{stop=true;});
    QObject::connect(go,&QPushButton::clicked,[&]{
        if(job.joinable())job.join();
        Options o{field[0]->text(),field[1]->text(),field[2]->text(),field[3]->text(),field[4]->text(),field[5]->text(),field[6]->text(),threshold->value(),method->currentIndex()==1};
        stop=false;go->setEnabled(false);log->setPlainText("正在处理本次输入…");
        job=std::thread([&,o]{
            QString result;
            try{result=run(o,stop);}catch(std::exception& e){result=QString::fromUtf8(e.what());}
            QMetaObject::invokeMethod(&win,[=]{log->setPlainText(result);go->setEnabled(true);},Qt::QueuedConnection);
        });
    });
    win.resize(820,600);win.show();int rc=app.exec();stop=true;if(job.joinable())job.join();return rc;
}
