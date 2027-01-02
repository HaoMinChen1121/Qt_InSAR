#pragma once
#include "algorithms/Terrain/TerrainGrid.h"
#include <QMenu>
#include <QFormLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QGroupBox>
#include <QLineEdit>
#include <QCheckBox>
namespace terrain {
struct GridHistory {
    static QString key(QString datum){return "grids6642/"+datum;}
    static QStringList list(QString datum){
        return QSettings(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","GridLibrary").value(key(datum)).toStringList();
    }
    static void remember(QString datum,QString path){
        auto paths=list(datum);
        paths.removeAll(path);paths.prepend(path);
        QSettings(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","GridLibrary").setValue(key(datum),QStringList(paths.mid(0,8)));
    }
    static void clear(QString datum){QSettings(QSettings::IniFormat,QSettings::UserScope,"Qt_InSAR","GridLibrary").remove(key(datum));}
    static void menu(QPushButton* parent,QLineEdit* edit,QString datum){
        QMenu popup(parent);
        auto paths=list(datum);
        if(paths.isEmpty())popup.addAction("当前基准暂无记录")->setEnabled(false);
        for(auto path:paths){
            const bool exists=QFileInfo(path).isFile();
            auto action=popup.addAction((exists?QString():QStringLiteral("已失效 · "))+path);
            action->setEnabled(exists);
            QObject::connect(action,&QAction::triggered,edit,[edit,path]{edit->setText(path);});
        }
        popup.addSeparator();
        auto clearAction=popup.addAction("清空当前基准记录（保留文件）");
        clearAction->setEnabled(!paths.isEmpty());
        QObject::connect(clearAction,&QAction::triggered,edit,[datum]{clear(datum);});
        popup.exec(parent->mapToGlobal(QPoint(0,parent->height())));
    }
};

class GridReview : public QDialog {
public:
    GridReview(QWidget* parent,const TerrainProfile& p,const TerrainGrid& test):QDialog(parent){
        setWindowTitle("高程转换核验");
        auto layout=new QVBoxLayout(this);
        layout->setSpacing(10);
        auto group=[&](QString title){
            auto box=new QGroupBox(title,this);layout->addWidget(box);
            auto form=new QFormLayout(box);form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            return form;
        };
        auto row=[](QFormLayout* form,QString title,QString value){
            auto label=new QLabel;
            label->setTextFormat(Qt::PlainText);label->setWordWrap(true);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
            label->setText(value.isEmpty()?QStringLiteral("未声明"):value);
            form->addRow(title,label);
        };
        auto id=test.gridIdentity(),c=test.coverage(),e=c["example"].toObject();
        const bool manual=test.needsReview;
        const bool partial=c["usable"].toInt()!=c["samples"].toInt();
        auto source=group("格网与识别依据");
        auto file=new QLineEdit(p.grid);file->setReadOnly(true);file->setToolTip(p.grid);
        source->addRow("格网文件",file);
        row(source,"所选基准",VerticalReference::name(p.datum));
        const auto mode=id["evidence"].toString();
        row(source,"识别依据",mode.startsWith("reference")?QString("参考文件校验通过 · ")+id["referenceFile"].toString():
            mode=="declared"?"格网声明完整，来源未认证":manual?"声明不完整，需人工核对":"已在本机人工核对");
        row(source,"识别模型",id["model"].toString());
        if(!id["filenameHint"].toString().isEmpty())row(source,"文件名线索",id["filenameHint"].toString()+"（仅供参考）");
        auto field=[&](QString key){auto v=id[key].toString();return v.isEmpty()?QStringLiteral("未声明"):v;};
        row(source,"类型 / 方向 / 单位",field("type")+" / "+field("direction")+" / "+field("unit"));
        auto coverage=group("空间覆盖抽检");
        row(coverage,"格网命中",QString("%1 / %2    联合有效 %3").arg(c["gridHits"].toInt()).arg(c["samples"].toInt()).arg(c["usable"].toInt()));
        row(coverage,"判断",e.isEmpty()?"未找到联合有效样点，请检查覆盖范围和无效值。":
            partial?"部分样点不可用，格网外不补零。":"抽检点全部有效，完整覆盖仍需逐点检查。");
        auto sample=group("高程转换预览");
        row(sample,"计算约定",VerticalReference::rule(p.datum));
        if(!e.isEmpty()){
            row(sample,"样点",QString("第 %1 行，第 %2 列").arg(e["row1"].toInt()).arg(e["column1"].toInt()));
            auto metres=[&](QString k){return QString::number(e[k].toDouble(),'f',3)+" 米";};
            row(sample,"输入高程",metres("sourceM"));
            row(sample,"改正量",(e["offsetM"].toDouble()>0?QString("+"):QString())+metres("offsetM"));
            row(sample,"椭球高",metres("ellipsoidM"));
        }else row(sample,"椭球高","无可用预览");
        auto buttons=new QDialogButtonBox;
        auto back=buttons->addButton("返回检查",QDialogButtonBox::RejectRole);
        auto use=buttons->addButton("使用此格网",QDialogButtonBox::AcceptRole);
        if(manual){
            auto check=new QCheckBox("我已根据格网说明核对模型、区域、米制单位和改正方向");
            layout->addWidget(check);use->setEnabled(false);
            connect(check,&QCheckBox::toggled,use,&QPushButton::setEnabled);
        }
        layout->addWidget(buttons);
        (partial||manual?back:use)->setDefault(true);
        connect(buttons,&QDialogButtonBox::accepted,this,&QDialog::accept);
        connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
        resize(560,sizeHint().height());
    }
};
}
