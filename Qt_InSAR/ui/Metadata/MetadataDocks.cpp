#include "ui/mainwindow.h"
#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QMenu>
#include <QTreeWidget>
#include "ui/Metadata/SarMetadataPanel.h"
#include "ui/Dialogs/Terrain/TerrainMetadataPanel.h"

void MainWindow::initSarMetadataPanel()
{
    mSarMetadataDock = new QDockWidget(QStringLiteral("SAR 元数据"), this);
    mSarMetadataDock->setObjectName("SarMetadataDock");
    mSarMetadataDock->setAllowedAreas(Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    mSarMetadataDock->setMinimumWidth(280);
    mSarMetadataDock->setMaximumWidth(600);

    mSarMetadataPanel = new SarMetadataPanel(mSarMetadataDock);
    mSarMetadataDock->setWidget(mSarMetadataPanel);

    addDockWidget(Qt::RightDockWidgetArea, mSarMetadataDock);
    mTerrainDock = new QDockWidget(QStringLiteral("DEM / DSM 元数据"), this);
    mTerrainDock->setObjectName("TerrainMetadataDock");
    mTerrainDock->setMinimumWidth(280);
    mTerrainDock->setMaximumWidth(600);
    mTerrainDock->setAllowedAreas(Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    mTerrainPanel = new TerrainMetadataPanel(mTerrainDock);
    mTerrainDock->setWidget(mTerrainPanel);
    addDockWidget(Qt::RightDockWidgetArea, mTerrainDock);
    tabifyDockWidget(mSarMetadataDock, mTerrainDock);
    mPhaseDock = new QDockWidget(QStringLiteral("处理产品元数据"), this);
    mPhaseDock->setObjectName("PhaseMetadataDock");
    mPhaseInfo = new QTreeWidget(mPhaseDock);
    mPhaseInfo->setHeaderLabels({"属性", "值"});
    mPhaseInfo->setRootIsDecorated(true);
    mPhaseInfo->setIndentation(13);
    mPhaseInfo->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(mPhaseInfo, &QTreeWidget::customContextMenuRequested, this, [this](QPoint p) {
        auto item = mPhaseInfo->itemAt(p);
        if (!item)
            return;
        QMenu menu;
        auto copy = menu.addAction(tr("复制属性值"));
        auto all = menu.addAction(tr("复制全部属性"));
        auto choice = menu.exec(mPhaseInfo->viewport()->mapToGlobal(p));
        if (choice == copy)
            QApplication::clipboard()->setText(item->text(1));
        if (choice == all) {
            QStringList lines;
            for (QTreeWidgetItemIterator it(mPhaseInfo); *it; ++it)
                lines << (*it)->text(0) + "\t" + (*it)->text(1);
            QApplication::clipboard()->setText(lines.join("\n"));
        }
    });
    mPhaseDock->setMinimumWidth(375);
    mPhaseInfo->setColumnWidth(0, 172);
    mPhaseInfo->setWordWrap(true);
    mPhaseInfo->setTextElideMode(Qt::ElideMiddle);
    mPhaseInfo->setAlternatingRowColors(true);
    mPhaseDock->setWidget(mPhaseInfo);
    addDockWidget(Qt::RightDockWidgetArea, mPhaseDock);
    tabifyDockWidget(mSarMetadataDock, mPhaseDock);
    resizeDocks({mSarMetadataDock}, {320}, Qt::Horizontal);
    mSarMetadataDock->raise();
}

void MainWindow::showTerrainTab(bool terrain)
{
    auto dock = terrain ? mTerrainDock : mSarMetadataDock;
    dock->show();
    dock->raise();
}

void MainWindow::cancelTerrainJobs()
{
    for (auto w : findChildren<QWidget*>())
        if (auto stats = dynamic_cast<terrain::TerrainStatsView*>(w))
            stats->cancelForExit();
}
