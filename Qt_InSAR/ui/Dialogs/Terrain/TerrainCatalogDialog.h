#pragma once
#include "ui/Dialogs/Terrain/TerrainDirectory.h"
#include "io/Terrain/TerrainCatalog.h"
#include <QDoubleSpinBox>
namespace terrain {
class TerrainCatalogDialog final:public QDialog {
    TerrainCatalog catalog;
    QTreeWidget* table=new QTreeWidget;
    QLineEdit* search=new QLineEdit;
    QLabel* status=new QLabel;
    QLabel* root=new QLabel;
    QCheckBox* area=new QCheckBox("按范围相交筛选");
    QDoubleSpinBox* coords[4]{};
    QPushButton* choose=new QPushButton("选择目录…");
    QPushButton* refresh=new QPushButton("更新索引");
    QPushButton* cancel=new QPushButton("取消扫描");
    QPushButton* open=new QPushButton("加载选中产品");
    QFutureWatcher<TerrainCatalog> watcher;
    std::shared_ptr<std::atomic_bool> stop=std::make_shared<std::atomic_bool>(false);
    void filter(){
        if(cancel->isEnabled())return;
        auto key=search->text().trimmed();
        CatalogBounds region{coords[0]->value(),coords[1]->value(),coords[2]->value(),coords[3]->value()};
        int shown=0,unknown=0;
        for(int i=0;i<table->topLevelItemCount();++i){
            auto row=table->topLevelItem(i);
            auto bounds=CatalogBounds::read(row->data(0,Qt::UserRole).toJsonArray());
            if(!bounds.valid())++unknown;
            bool visible=(!area->isChecked()||bounds.intersects(region))&&row->data(1,Qt::UserRole).toString().contains(key,Qt::CaseInsensitive);
            row->setHidden(!visible);
            if(!visible)row->setSelected(false);
            shown+=visible;
        }
        status->setText(area->isChecked()&&!region.valid()?"南纬界不能大于北纬界":
            QString("显示 %1 / %2 项  ·  范围未知 %3 项  ·  仅按外接矩形筛选，未检查有效像元").arg(shown).arg(table->topLevelItemCount()).arg(unknown));
    }
    void populate(){
        root->setText(catalog.root.isEmpty()?"选择一个本地地形目录建立索引，自动包含子目录。":catalog.root);
        refresh->setEnabled(!catalog.root.isEmpty());table->clear();
        for(auto value:catalog.rows){
            auto o=value.toObject();QString path=o["path"].toString();
            auto a=o["bounds"].toArray();QStringList parts;
            for(auto n:a)parts<<QString::number(n.toDouble(),'f',5);
            QString problem=o["problem"].toString();
            QStringList fields{o["name"].toString(),o["reader"].toString(),o["crs"].toString(),
                o["datum"].toString(),parts.isEmpty()?QStringLiteral("未知"):parts.join(", "),
                problem.isEmpty()?o["warning"].toString("待加载复核"):problem,path};
            if(fields[5].isEmpty())fields[5]="待加载复核";
            auto row=new QTreeWidgetItem(table,fields);
            row->setData(0,Qt::UserRole,a);row->setData(1,Qt::UserRole,fields.join(" "));
            row->setData(2,Qt::UserRole,o["stamp"].toString());
            row->setDisabled(!problem.isEmpty());
            for(int c=0;c<fields.size();++c)row->setToolTip(c,fields[c]+"\n"+path);
        }
        filter();
    }
    void scan(QString dir){
        if(dir.isEmpty()||watcher.isRunning())return;
        if(!catalog.root.isEmpty()&&QFileInfo(dir)!=QFileInfo(catalog.root)&&
           QMessageBox::question(this,"切换索引目录","新目录扫描成功后会替换上次索引。原始文件和工程图层保持不变。继续吗？",
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
        *stop=false;choose->setEnabled(false);refresh->setEnabled(false);open->setEnabled(false);
        area->setEnabled(false);search->setEnabled(false);for(auto box:coords)box->setEnabled(false);
        cancel->setEnabled(true);status->setText("正在扫描，完成后替换上次目录索引…");
        watcher.setFuture(QtConcurrent::run([dir,flag=stop]{return TerrainCatalog::scan(dir,*flag);}));
    }
public:
    QStringList paths;
    explicit TerrainCatalogDialog(QWidget* parent):QDialog(parent){
        setWindowTitle("地形目录索引与覆盖查询");resize(1120,580);
        auto layout=new QVBoxLayout(this);auto bar=new QHBoxLayout;
        search->setPlaceholderText("搜索产品、路径、坐标系或基准");
        bar->addWidget(choose);bar->addWidget(refresh);bar->addWidget(cancel);bar->addWidget(search,1);
        cancel->setEnabled(false);layout->addLayout(bar);root->setTextFormat(Qt::PlainText);root->setWordWrap(true);layout->addWidget(root);
        auto bounds=new QHBoxLayout;bounds->addWidget(area);
        int i=0;
        for(auto name:{"西","南","东","北"}){
            bounds->addWidget(new QLabel(name));
            auto box=coords[i]=new QDoubleSpinBox;int limit=i%2?90:180;
            box->setDecimals(7);box->setRange(-limit,limit);box->setValue(i<2?-limit:limit);
            box->setEnabled(false);bounds->addWidget(box);++i;
            connect(area,&QCheckBox::toggled,box,&QWidget::setEnabled);
            connect(box,QOverload<double>::of(&QDoubleSpinBox::valueChanged),this,[this]{filter();});
        }
        layout->addLayout(bounds);layout->addWidget(new QLabel("WGS 84 经纬度（度） · 西界大于东界表示跨日期变更线 · 点查询可令东西界、南北界分别相等"));
        table->setHeaderLabels({"产品","读取器","水平参考","交付基准判定","范围（西、南、东、北）","状态","路径"});
        table->setSelectionMode(QAbstractItemView::ExtendedSelection);table->setRootIsDecorated(false);
        table->setColumnWidth(0,190);table->setColumnWidth(2,155);table->setColumnWidth(4,290);
        table->setUniformRowHeights(true);layout->addWidget(table);
        auto footer=new QHBoxLayout;footer->addWidget(status,1);footer->addWidget(open);layout->addLayout(footer);
        connect(choose,&QPushButton::clicked,this,[this]{scan(QFileDialog::getExistingDirectory(this,"选择索引目录",catalog.root));});
        connect(refresh,&QPushButton::clicked,this,[this]{scan(catalog.root);});
        connect(cancel,&QPushButton::clicked,this,[this]{*stop=true;status->setText("正在取消…");});
        connect(&watcher,&QFutureWatcherBase::finished,this,[this]{
            auto result=watcher.result();choose->setEnabled(true);refresh->setEnabled(!catalog.root.isEmpty());
            cancel->setEnabled(false);open->setEnabled(true);area->setEnabled(true);search->setEnabled(true);
            for(auto box:coords)box->setEnabled(area->isChecked());
            if(*stop){status->setText("已取消，原索引保留");return;}
            if(!result.error.isEmpty()){status->setText(result.error);return;}
            if(!result.save()){status->setText("保存失败，原索引保留");return;}
            catalog=result;populate();
        });
        connect(area,&QCheckBox::toggled,this,[this]{filter();});
        connect(search,&QLineEdit::textChanged,this,[this]{filter();});
        connect(open,&QPushButton::clicked,this,[this]{
            paths.clear();int stale=0;
            for(auto row:table->selectedItems()){
                if(row->isDisabled()||row->isHidden())continue;
                if(!TerrainCatalog::current(row->text(6),row->data(2,Qt::UserRole).toString())){
                    row->setText(5,"已变化，请更新索引");++stale;
                }else paths<<row->text(6);
            }
            if(stale){status->setText("文件缺失或已变化，请更新索引或取消选择这些项");return;}
            if(paths.isEmpty()){status->setText("请先选择可用产品");return;}
            accept();
        });
        catalog=TerrainCatalog::load();populate();if(!catalog.error.isEmpty())status->setText(catalog.error);
    }
    ~TerrainCatalogDialog()override{*stop=true;}
};
}
