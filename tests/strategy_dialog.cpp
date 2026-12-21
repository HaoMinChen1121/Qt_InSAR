#include "ui/Registration/RegistrationDialog.h"
#include <QApplication>
#include <QLabel>
#include <QSpinBox>
#include <QRadioButton>
#include <cassert>
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    RegistrationDialog dialog;
    RegistrationParams p;
    p.profiles[0].offsetPerBurst=32;
    p.profiles[2].offsetPerBurst=16;
    auto shows=[&](QString part) {
        for (auto label : dialog.findChildren<QLabel*>())
            if (label->text().contains(part)) return true;
        return false;
    };
    dialog.setParams(p);
    assert(shows(QStringLiteral("产品模式待确认")));
    p.masterPath=p.masterProductPath="synthetic.zip";
    p.productMode=ProductMode::TOPS_IW;
    dialog.setParams(p);
    assert(shows("S1 IW TOPS") && shows("= 15 "));
    auto group=dialog.findChild<QButtonGroup*>();
    assert(group);
    group->button(0)->click();
    assert(shows("= 32 ") && shows(QStringLiteral("快速预览")));
    group->button(2)->click();
    assert(shows("= 18 "));
    for (auto spin:dialog.findChildren<QSpinBox*>())
        if (spin->maximum()==128) spin->setValue(24);
    assert(dialog.params().offsetPerBurst==24 && shows("= 28 "));
    group->button(1)->click();
    group->button(2)->click();
    assert(dialog.params().offsetPerBurst==24);
}
