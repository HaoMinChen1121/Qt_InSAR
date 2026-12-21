#include "ui/Registration/RegistrationDialog.h"
#include <QApplication>
#include <QRadioButton>
#include <QComboBox>
#include <QAbstractSpinBox>
#include <QTabWidget>
#include <cassert>
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    RegistrationDialog dialog;
    RegistrationParams p;
    p.level=ProcessingLevel::Fast;
    p.resamplingMethod="Bilinear";
    p.coarseCorrOverride=CorrelationMethod::FFT_AMPLITUDE;
    p.profiles[2].offsetPerBurst=99;
    p.masterProductPath="master.zip";
    p.slaveProductPath="slave.zip";
    p.demPath="test.tif";
    p.outputDir="results";
    dialog.setParams(p);
    assert(!dialog.findChild<QRadioButton*>() && !dialog.findChild<QTabWidget*>());
    assert(!dialog.findChild<QComboBox*>() && !dialog.findChild<QAbstractSpinBox*>());
    const auto out=dialog.params();
    assert(out.level==ProcessingLevel::High && !out.coarseCorrOverride);
    assert(out.offsetPerBurst==16 && out.resamplingMethod=="Sinc");
    assert(out.masterPath==p.masterProductPath && out.slavePath==p.slaveProductPath);
    assert(out.demPath==p.demPath && out.outputDir==p.outputDir);
}
