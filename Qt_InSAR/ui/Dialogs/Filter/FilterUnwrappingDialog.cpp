#include "domain/params/ProcessingParameters.h"
#include "ui/Dialogs/Filter/FilterUnwrappingDialog.h"
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFileDialog>
#include <QPushButton>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QCheckBox>

FilterUnwrappingDialog::FilterUnwrappingDialog(QWidget* parent):QDialog(parent){
    setWindowTitle(tr("滤波与解缠 · 产品设置"));
    auto layout=new QFormLayout(this);
    coherence=new QDoubleSpinBox;concentration=new QDoubleSpinBox;
    for(auto box:{coherence,concentration}){box->setRange(0,1);box->setSingleStep(.05);}
    looks=new QDoubleSpinBox;looks->setRange(1,10000);
    mcf=new QCheckBox(tr("使用 MCF 初始化（默认 MST）"));
    diagnostics=new QCheckBox(tr("保留原始解缠、残差点及重缠误差"));
    layout->addRow(tr("NCORRLOOKS 假设值"),looks);
    layout->addRow(mcf);layout->addRow(diagnostics);
    minimum=new QSpinBox;minimum->setRange(1,100000000);
    layout->addRow(tr("最低标准相干性"),coherence);
    layout->addRow(tr("最低相位集中度"),concentration);
    layout->addRow(tr("最小连通域像元数"),minimum);
    mask=new QLineEdit;output=new QLineEdit;
    mask->setPlaceholderText(tr("可选，同域同网格，1 陆地、0 水体"));
    output->setPlaceholderText(tr("默认在产品目录下的 unwrap"));
    auto chooseMask=new QPushButton(tr("掩膜…"));
    auto chooseDir=new QPushButton(tr("输出目录…"));
    layout->addRow(chooseMask,mask);layout->addRow(chooseDir,output);
    connect(chooseMask,&QPushButton::clicked,this,[this](){
        auto f=QFileDialog::getOpenFileName(this,tr("掩膜"),{},tr("GeoTIFF (*.tif *.tiff)"));
        if(!f.isEmpty())mask->setText(f);
    });
    connect(chooseDir,&QPushButton::clicked,this,[this](){
        auto f=QFileDialog::getExistingDirectory(this,tr("输出目录"));
        if(!f.isEmpty())output->setText(f);
    });
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    connect(buttons,&QDialogButtonBox::accepted,this,&QDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
    layout->addRow(buttons);
}
void FilterUnwrappingDialog::setFilterParams(const FilterParams& p){filter=p;}
FilterParams FilterUnwrappingDialog::filterParams() const{return filter;}
void FilterUnwrappingDialog::setUnwrappingParams(const UnwrappingParams& p){
    looks->setValue(p.looks);mcf->setChecked(p.mcf);diagnostics->setChecked(p.diagnostics);
    for(auto box:{mcf,diagnostics})box->setEnabled(p.snaphu&&p.mode!=3);
    looks->setEnabled(p.snaphu&&p.mode!=3);concentration->setEnabled(!p.snaphu&&p.mode!=3);
    mask->setEnabled(p.mode!=3);minimum->setEnabled(p.mode!=3);coherence->setEnabled(p.mode!=3);
    params=p;coherence->setValue(p.coherenceThreshold);concentration->setValue(p.concentrationThreshold);
    minimum->setValue(p.minRegionSize);mask->setText(p.maskPath);output->setText(p.outputDir);
}
UnwrappingParams FilterUnwrappingDialog::unwrappingParams() const{
    auto p=params;
    parameters::unwrap(p, {{"looks",looks->value()},{"threshold",coherence->value()},
        {"minArea",minimum->value()},{"mcf",mcf->isChecked()},{"diagnostics",diagnostics->isChecked()}});
    p.concentrationThreshold=concentration->value();
    p.maskPath=mask->text().trimmed();p.outputDir=output->text().trimmed();
    return p;
}
