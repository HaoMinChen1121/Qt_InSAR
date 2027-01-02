#include "ui/mainwindow.h"
#include "renderers/ProductPresentation.h"
#include "ui/Dialogs/Alos69.h"
#include "ui/Metadata/LosLegend.h"
#include "ui/Radar/NisarDisplay.h"
#include "ui/Metadata/RdMetadata.h"
#include "ui/Metadata/RegistrationMetadata.h"
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QTreeWidget>

void MainWindow::clearPhaseMetadata()
{
    resetLosView();
    mPhaseInfo->clear();
    showOutputGrid({}, {});
}

bool MainWindow::showPhaseMetadata(const QString& path, const QString& manifest)
{
    const bool hadFrames = !burstFrames.isEmpty();
    resetLosView();
    if (path.isEmpty())
        return false;

    const QFileInfo file(path);
    const auto display = bandStyle::presentation(path, manifest);
    double nisarLimit = 0;
    if (alosui::metadata(mPhaseInfo, path)) {
        bandStyle::appendMetadata(mPhaseInfo, display);
        showOutputGrid({}, {});
    } else if (nisarView::show(mPhaseInfo, display, nisarLimit)) {
        if (losLegend) {
            losLegend->limit = nisarLimit;
            losLegend->update();
        }
        showOutputGrid({}, {});
    } else if (rdDisplay::show(mPhaseInfo, path, manifest) ||
               registrationMetadata::show(mPhaseInfo, path, manifest)) {
        showOutputGrid({}, {});
    } else if (file.dir().exists("asfdiagnostic.qsar")) {
        showAsfMetadata(path);
    } else if (file.dir().exists("burst.qsar")) {
        if (!showBurstMetadata(file, hadFrames))
            return false;
    } else {
        if (!showPhaseReport(path, display)) {
            if (!display.known())
                return false;
            mPhaseInfo->clear();
            showOutputGrid({}, {});
        }
        bandStyle::appendMetadata(mPhaseInfo, display);
    }
    mPhaseDock->show();
    mPhaseDock->raise();
    return true;
}
