#include <QtCore>
#include <QApplication>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QFileDialog>
#include <QComboBox>
#include <QCheckBox>
#include <QTreeWidget>
#include <QDoubleSpinBox>
#include <QPlainTextEdit>
#include "Experiment.h"
#include <thread>
using namespace experiment;
int main(int argc,char** argv){
    std::atomic_bool stop{false};
    if(argc==10||argc==13){
        QCoreApplication app(argc,argv);
        auto a=app.arguments();
        try{
            Options opt{a[1],a[2],a[3],a[4],a[5],a[6],a[7],a[8].toDouble(),a[9]=="MCF"};opt.sweep=a[8]=="sweep"; if(argc==13){opt.radarPhase=a[10];opt.radarCoh=a[11];opt.lookup=a[12];} if(qEnvironmentVariableIsSet("S1_NCORRLOOKS"))opt.looks=qEnvironmentVariable("S1_NCORRLOOKS").toDouble();qInfo().noquote()<<run(opt,stop);
            return 0;
        }catch(std::exception& e){qCritical()<<e.what();return 1;}
    }
    QApplication app(argc,argv);
    QWidget win;
    win.setWindowTitle("S1UnwrapTest  |  V6.4.5.1  ·  DEFO");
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
    auto threshold=new QDoubleSpinBox;threshold->setRange(0,1);threshold->setSingleStep(.05);threshold->setValue(.3);
    auto method=new QComboBox;method->addItems({"MST","MCF (CS2 非商业)"});
    layout->addWidget(new QLabel("相干阈值 / 初始化"),7,0);layout->addWidget(threshold,7,1);layout->addWidget(method,7,2);
    auto go=new QPushButton("运行并对照");auto cancel=new QPushButton("取消");
    auto log=new QPlainTextEdit;log->setReadOnly(true);
    layout->addWidget(go,8,1);layout->addWidget(cancel,8,2);auto sweep=new QCheckBox("五档批量 0.60 → 0.20");
    auto radar=new QCheckBox("同时对照雷达域（单档）");
    auto looks=new QDoubleSpinBox;looks->setRange(.01,10000);looks->setValue(23.8);looks->setPrefix("NCORRLOOKS 假设 ");
    layout->addWidget(sweep,9,0);layout->addWidget(looks,9,1);layout->addWidget(radar,9,2);
    auto meta=new QTreeWidget;meta->setHeaderLabels({"解缠产品元数据","值"});meta->setColumnWidth(0,175);
    auto inspect=new QPushButton("读取产品报告");
    layout->addWidget(inspect,10,0);layout->addWidget(meta,11,0,1,2);layout->addWidget(log,11,2);
    layout->setColumnStretch(1,2);layout->setColumnStretch(2,2);
    auto display=[=](QString path){
        if(QFileInfo(path).fileName()=="quality.json" && !QFileInfo::exists(path)){
            QFile summary(QFileInfo(path).dir().filePath("comparison.json"));
            if(summary.open(QIODevice::ReadOnly)){
                auto rows=QJsonDocument::fromJson(summary.readAll()).object()["fixedComparison"].toArray();
                if(!rows.isEmpty())path=QFileInfo(path).dir().filePath(rows.first().toObject()["folder"].toString()+"/quality.json");
            }
        }
        QFile f(path);meta->clear();
        if(!f.open(QIODevice::ReadOnly))return;
        auto obj=QJsonDocument::fromJson(f.readAll()).object();
        for(auto it=obj.begin();it!=obj.end();++it){
            auto node=new QTreeWidgetItem(meta,QStringList{it.key(),it.value().toVariant().toString()});
            auto child=it.value().toObject();
            for(auto j=child.begin();j!=child.end();++j)new QTreeWidgetItem(node,QStringList{j.key(),j.value().toVariant().toString()});
        }
    };
    QObject::connect(inspect,&QPushButton::clicked,[=]{display(QFileDialog::getOpenFileName(nullptr,"选择 quality.json",{},"quality.json (quality.json)"));});
    std::thread job;
    QObject::connect(cancel,&QPushButton::clicked,[&]{stop=true;});
    QObject::connect(go,&QPushButton::clicked,[&]{
        if(job.joinable())job.join();
        Options o{field[0]->text(),field[1]->text(),field[2]->text(),field[3]->text(),field[4]->text(),field[5]->text(),field[6]->text(),threshold->value(),method->currentIndex()==1};
        o.looks=looks->value();o.sweep=sweep->isChecked();
        if(radar->isChecked()){
            if(o.sweep||!o.phase.endsWith("_wrapped_phase.tif")){log->setPlainText("请使用单档和标准地图产品");return;}
            QString prefix=o.phase.left(o.phase.size()-18);
            o.lookup=prefix+"_radar_index.tif";
            QString base=QFileInfo(prefix).dir().absoluteFilePath("../radar/")+QFileInfo(prefix).fileName();
            o.radarPhase=base+"_filtered_phase.tif";o.radarCoh=base+"_coh.tif";
        }
        stop=false;go->setEnabled(false);log->setPlainText("正在处理本次输入…");
        job=std::thread([&,o]{
            QString result;
            try{result=run(o,stop);}catch(std::exception& e){result=QString::fromUtf8(e.what());}
            QMetaObject::invokeMethod(&win,[=]{log->setPlainText(result);if(result.contains('\n'))display(result.section('\n',0,0)+"/quality.json");go->setEnabled(true);},Qt::QueuedConnection);
        });
    });
    win.resize(820,600);win.show();int rc=app.exec();stop=true;if(job.joinable())job.join();return rc;
}
