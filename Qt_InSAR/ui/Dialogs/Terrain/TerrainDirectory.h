#include "io/Terrain/TerrainProfileStore.h"
#pragma once
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include <QFileDialog>
#include "io/Terrain/HgtImport.h"
#include <QTreeWidget>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QHeaderView>
#include <QToolButton>
#include <QMenu>
#include <QCheckBox>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QHBoxLayout>
#include <functional>
#include <memory>

namespace terrain {
inline QString importHgtIfNeeded(QWidget* parent,const QString& path,const QString& key={}){
    if(QFileInfo(path).suffix().toLower()!="zip")return path;
    try{
        if(!HgtReader::archive(QFileInfo(path).fileName()))throw std::runtime_error("请选择标准命名的单瓦片 HGT ZIP");
        auto h=HgtFiles::locate(path);
        Raster input;
        if(!h.problem.isEmpty()||!input.open(h.source))throw std::runtime_error("无法读取 ZIP 根目录中的单个 HGT");
        auto id=TerrainReaderFactory::identify(path,input.m);
        if(!id.matched()||(!TerrainReaderFactory::acceptsEntry(key,id)&&TerrainReaderFactory::compatibleProduct(key,id).isEmpty()))
            throw std::runtime_error(("规格不匹配，请核对产品或使用自动识别 "+id.errors.join("、")).toUtf8().constData());
        auto dest=QFileDialog::getExistingDirectory(parent,QStringLiteral("选择解压位置，将新建子目录 ")+h.outputName(),QFileInfo(path).absolutePath());
        if(!dest.isEmpty())return extractHgt(path,dest);
    }catch(const std::exception& ex){
        QMessageBox::warning(parent,QStringLiteral("HGT 导入"),QString::fromUtf8(ex.what()));
    }
    return {};
}
inline bool confirmProduct(QWidget* parent,const ProductEntry& entry,const Identification& id,
                           const Metadata& m,QString& choice){
    choice.clear();
    if(TerrainReaderFactory::acceptsEntry(entry.key,id)){
        if(entry.key=="hgt")choice="generic";
        return true;
    }
    const auto code=TerrainReaderFactory::compatibleProduct(entry.key,id);
    if(code.isEmpty()){
        QString reason=id.errors.join("、");
        if(reason.isEmpty())reason=QStringLiteral("实际识别为 %1，尺寸 %2 × %3。请核对产品标识、分辨率和覆盖范围。")
            .arg(id.matched()?id.title():QStringLiteral("通用栅格")).arg(m.w).arg(m.h);
        QMessageBox::warning(parent,entry.label,reason);
        return false;
    }
    QMessageBox box(QMessageBox::Question,entry.label,
        QStringLiteral("%1 · %2 × %3 · %4″\n网格符合 %5，缺少发行标识。指定产品仅记录用户选择，高程基准仍待确认。")
        .arg(id.tile).arg(m.w).arg(m.h).arg(id.spec["latitudeArcSeconds"].toInt()).arg(entry.label),
        QMessageBox::Cancel,parent);
    box.setTextFormat(Qt::PlainText);
    if(!id.hints.isEmpty())box.setInformativeText(id.hints.join("、"));
    auto assign=box.addButton("按 "+entry.label+" 导入",QMessageBox::AcceptRole);
    auto generic=box.addButton("作为通用 HGT 打开",QMessageBox::ActionRole);
    box.button(QMessageBox::Cancel)->setText(QStringLiteral("取消"));
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if(box.clickedButton()==assign)choice=code;
    else if(box.clickedButton()==generic)choice="generic";
    return !choice.isEmpty();
}
inline QToolButton* professionalButton(QWidget* parent,const QIcon& icon,
                                        std::function<void(ProductEntry)> select){
    auto button=new QToolButton(parent);
    button->setObjectName("terrainProfessionalMenu");
    button->setText(QStringLiteral("专业产品"));
    button->setIcon(icon);button->setIconSize(QSize(32,32));
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setAutoRaise(true);
    auto menu=new QMenu(button);
    for(const auto& r:TerrainReaderFactory::registry()){
        if(r.entries.isEmpty())continue;
        auto family=menu->addMenu(r.menu);
        for(const auto& e:r.entries){
            auto action=family->addAction(e.label);
            action->setObjectName("terrainEntry_"+e.key);
            QObject::connect(action,&QAction::triggered,button,[select,e]{select(e);});
        }
    }
    button->setMenu(menu);
    return button;
}

// Recheck the selected file after scanning. Do not replace existing settings.
inline bool prepareSelection(QWidget* parent,const QString& path,const QString& key={}){
    Raster input;
    if(!input.open(path)){
        QMessageBox::warning(parent,QStringLiteral("高程产品"),QStringLiteral("无法读取 ")+path);
        return false;
    }
    const auto id=TerrainReaderFactory::identify(path,input.m);
    if((id.candidate()&&!id.matched())||!TerrainReaderFactory::acceptsEntry(key,id)){
        QMessageBox::warning(parent,QStringLiteral("产品规格不匹配"),path+"\n"+id.errors.join("、"));
        return false;
    }
    TerrainProfile profile;
    if(!id.inferred())return configure(parent,path,profile,false);
    if(terrain::ProfileStore::load(path,profile))return true;
    profile.kind=id.spec.value("surface").toString();
    profile.source=id.title()+QStringLiteral("（规格推断）");
    if(terrain::ProfileStore::save(path,profile))return true;
    QMessageBox::warning(parent,QStringLiteral("高程产品"),QStringLiteral("无法保存本机设置 ")+path);
    return false;
}

class TerrainDirectory final:public QDialog {
    QString folder,filter;
    QTreeWidget* table=new QTreeWidget;
    QCheckBox* recursive=new QCheckBox(QStringLiteral("包含子目录"));
    QLabel* status=new QLabel;
    QPushButton* load=new QPushButton(QStringLiteral("加载选中产品"));
    QPushButton* all=new QPushButton(QStringLiteral("全选可用项"));
    QPushButton* none=new QPushButton(QStringLiteral("清空选择"));
    QPushButton* rescan=new QPushButton(QStringLiteral("重新扫描"));
    QFutureWatcher<QVector<DirectoryItem>> watcher;
    std::shared_ptr<std::atomic_bool> stop=std::make_shared<std::atomic_bool>(false);

    void updateCount(){
        int count=0;
        for(int i=0;i<table->topLevelItemCount();++i)
            if(table->topLevelItem(i)->checkState(0)==Qt::Checked)++count;
        status->setText(QStringLiteral("共 %1 项，已选 %2 项").arg(table->topLevelItemCount()).arg(count));
        load->setEnabled(count>0);
    }
    void mark(Qt::CheckState state){
        QSignalBlocker guard(table);
        for(int i=0;i<table->topLevelItemCount();++i){
            auto item=table->topLevelItem(i);
            if(!item->isDisabled())item->setCheckState(0,state);
        }
        updateCount();
    }
    void scan(){
        if(watcher.isRunning())return;
        table->clear();
        load->setEnabled(false);all->setEnabled(false);none->setEnabled(false);
        recursive->setEnabled(false);rescan->setEnabled(false);
        status->setText(QStringLiteral("正在扫描…"));
        auto dir=folder,key=filter;
        auto flag=stop;
        bool deep=recursive->isChecked();
        watcher.setFuture(QtConcurrent::run([dir,key,flag,deep]{
            return TerrainReaderFactory::scan(dir,deep,key,flag.get());
        }));
    }
    void populate(){
        QSignalBlocker guard(table);
        for(const auto& row:watcher.result()){
            const auto& id=row.id;
            auto item=new QTreeWidgetItem(table);
            item->setText(0,TerrainReaderFactory::shortName(row.path,id));
            item->setText(1,id.matched()?id.format:QStringLiteral("通用"));
            if(row.width)item->setText(2,QString("%1 × %2").arg(row.width).arg(row.height));
            item->setText(3,id.inferred()?id.spec.value("model").toString()+QStringLiteral("（推断）"):QStringLiteral("待确认"));
            item->setText(4,row.selectable()?(id.confidence()):row.problem);
            item->setText(5,QDir(folder).relativeFilePath(row.path));
            item->setData(0,Qt::UserRole,row.path);
            for(int c=0;c<6;++c)item->setToolTip(c,row.path+"\n"+row.problem);
            item->setCheckState(0,Qt::Unchecked);
            item->setDisabled(!row.selectable());
        }
        all->setEnabled(true);none->setEnabled(true);recursive->setEnabled(true);rescan->setEnabled(true);
        updateCount();
    }
public:
    TerrainDirectory(QWidget* parent,const QString& dir,const QString& key={}):QDialog(parent),folder(dir),filter(key){
        setWindowTitle(QStringLiteral("打开地形目录"));resize(1020,510);
        auto layout=new QVBoxLayout(this);
        auto title=new QLabel(dir);title->setTextFormat(Qt::PlainText);title->setWordWrap(true);
        layout->addWidget(title);
        auto tools=new QHBoxLayout;
        recursive->setChecked(true);
        tools->addWidget(recursive);tools->addWidget(rescan);tools->addStretch();
        tools->addWidget(all);tools->addWidget(none);layout->addLayout(tools);
        table->setHeaderLabels({"产品 / 瓦片","格式","尺寸","规范基准","状态","相对路径"});
        table->setRootIsDecorated(false);table->setAlternatingRowColors(true);
        table->setColumnWidth(0,205);table->setColumnWidth(1,70);table->setColumnWidth(2,130);
        table->setColumnWidth(3,145);table->setColumnWidth(4,140);
        layout->addWidget(table);
        auto hint=new QLabel(QStringLiteral("通用栅格可能是其他类型影像，请逐项核对。新识别的专业产品只加载显示，不自动设为处理地形。"));
        hint->setWordWrap(true);layout->addWidget(hint);
        auto foot=new QHBoxLayout;
        auto cancel=new QPushButton(QStringLiteral("取消"));
        foot->addWidget(status);foot->addStretch();foot->addWidget(load);foot->addWidget(cancel);layout->addLayout(foot);
        connect(&watcher,&QFutureWatcher<QVector<DirectoryItem>>::finished,this,[this]{populate();});
        connect(rescan,&QPushButton::clicked,this,[this]{scan();});
        connect(recursive,&QCheckBox::toggled,this,[this]{scan();});
        connect(all,&QPushButton::clicked,this,[this]{mark(Qt::Checked);});
        connect(none,&QPushButton::clicked,this,[this]{mark(Qt::Unchecked);});
        connect(table,&QTreeWidget::itemChanged,this,[this]{updateCount();});
        connect(cancel,&QPushButton::clicked,this,&QDialog::reject);
        connect(load,&QPushButton::clicked,this,&QDialog::accept);
        scan();
    }
    ~TerrainDirectory()override{stop->store(true);}
    QStringList selected()const{
        QStringList paths;
        for(int i=0;i<table->topLevelItemCount();++i){
            auto item=table->topLevelItem(i);
            if(!item->isDisabled()&&item->checkState(0)==Qt::Checked)paths<<item->data(0,Qt::UserRole).toString();
        }
        return paths;
    }
};
}
