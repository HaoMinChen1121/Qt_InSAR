#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <functional>
#include "SARibbonMainWindow.h"
#include "domain/params/RegistrationParams.h"
#include "domain/params/InterferogramParams.h"
#include "domain/params/FilterUnwrapParams.h"

class SARibbonCategory;
class QAction;
class QDir;
class QFileInfo;
namespace bandStyle
{
struct Presentation;
}
class SARibbonPanel;
class QCloseEvent;
class QLineEdit;
class QToolButton;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;
class LosLegend;
class QgsRubberBand;

class MapCanvasWidget;
class LayerPanel;
class ProcessingMonitorPanel;
class OverviewWidget;
class SarMetadataPanel;
class TerrainMetadataPanel;
class QTreeWidget;
class QDockWidget;

class ApplicationController;

class MainWindow : public SARibbonMainWindow
{
    Q_OBJECT
public:
    std::function<void(QString)> openAsf;
    QString asfPath, asfBand;
    QJsonObject asfStats;

    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

    LayerPanel* layerPanel() const { return mLayerPanel; }
    MapCanvasWidget* mapCanvasWidget() const { return mMapCanvasWidget; }
    ProcessingMonitorPanel* processingMonitorPanel() const { return mMonitorPanel; }
    OverviewWidget* overviewWidget() const { return mOverviewWidget; }
    TerrainMetadataPanel* terrainPanel() const { return mTerrainPanel; }
    QAction* projectAction() const { return mProjectAction; }
    QAction* canvasAction() const { return mCanvasAction; }
    QAction* followAction() const { return mFollowAction; }
    void showOutputGrid(const QString& file, const QJsonObject& report);
    void editTerrainHeight(QString path);
    void exportTerrainHeight(QString path);
    QString processingTerrainPath() const { return mIfgParams.demPath; }
    TerrainProfile processingTerrainProfile() const { return mIfgParams.terrainProfile; }
    void setActiveTerrain(const QString& path, const QString& caption = QString());
    void clearPhaseMetadata();
    bool showPhaseMetadata(const QString& path, const QString& productManifest = QString());
    void showTerrainTab(bool terrain);
    SarMetadataPanel* sarMetadataPanel() const { return mSarMetadataPanel; }

    void setAppController(ApplicationController* ctrl) { mAppController = ctrl; }
    ApplicationController* appController() const { return mAppController; }

    // ── 配准控件访问器 (供 ApplicationController 使用) ──
    RegistrationParams& regParams() { return mRegParams; }
    QToolButton* masterButton() const { return mBtnMaster; }
    QToolButton* slaveButton() const { return mBtnSlave; }
    QLabel* masterInfoLabel() const { return mLblMasterInfo; }
    QLabel* slaveInfoLabel() const { return mLblSlaveInfo; }
    void updateImageSelectionLabel(QLabel* label, const QString& path);

    // ── 配准辅助方法 ──
    RegistrationParams collectRegParams() const;

private:
    void showAsfMetadata(const QString& path);
    bool showBurstMetadata(const QFileInfo& file, bool hadFrames);
    bool showPhaseReport(const QString& path, const bandStyle::Presentation& display);
    void showReferenceFrames(const QString& path, const QJsonObject& doc);
    bool showBurstFrames(const QDir& dir, const QString& stem, bool hadFrames);
    void cancelTerrainJobs();
    void cancelDeformationJobs();

    QList<QgsRubberBand*> burstFrames;
    QStringList burstFiles;
    bool eventFilter(QObject*, QEvent*) override;
    QgsRubberBand* losFrame = nullptr;
    LosLegend* losLegend = nullptr;
    void resetLosView();
    // 文件页
    void createCategoryFile(SARibbonCategory* page);
    // 影像配准页
    void createCategoryRegistration(SARibbonCategory* page);
    // 干涉图生成页
    void createCategoryInterferogram(SARibbonCategory* page);
    // 滤波与解缠页
    void createCategoryFilterUnwrap(SARibbonCategory* page);
    void createCategoryTerrain(SARibbonCategory* page);
    void createCategoryPreprocessing(SARibbonCategory* page);
    // 地理编码页
    void createCategoryGeocoding(SARibbonCategory* page);
    // 形变分析页
    void createCategoryDeformation(SARibbonCategory* page);
    // 工作流页
    void createCategoryWorkflow(SARibbonCategory* page);
    // 批处理页
    void createCategoryBatch(SARibbonCategory* page);
    // 工具页
    void createCategoryTools(SARibbonCategory* page);

    void createQuickAccessBar();
    void createRightButtonGroup();
    QAction* createAction(const QString& text, const QString& iconurl, const QString& objName);

    void initUI();
    void initMapCanvas();
    void initLayerPanel();
    void initMonitorPanel();
    void initOverviewPanel();
    void initSarMetadataPanel();

    MapCanvasWidget* mMapCanvasWidget = nullptr;
    QDockWidget* mLayerDock = nullptr;
    LayerPanel* mLayerPanel = nullptr;
    QDockWidget* mMonitorDock = nullptr;
    ProcessingMonitorPanel* mMonitorPanel = nullptr;
    QDockWidget* mOverviewDock = nullptr;
    OverviewWidget* mOverviewWidget = nullptr;
    QDockWidget* mTerrainDock = nullptr;
    QLabel* mTerrainLabel = nullptr;
    QString mTerrainPath;
    QAction* mVerticalPoint = nullptr;
    void runVerticalQuality(bool batch, double lon = 0, double lat = 0);
    QAction *mProjectAction = nullptr, *mCanvasAction = nullptr, *mFollowAction = nullptr;
    QLabel* mGridRows[3] = {};
    void initSpatialActions();
    void addSpatialActions(SARibbonPanel* panel);
    TerrainMetadataPanel* mTerrainPanel = nullptr;
    QDockWidget* mPhaseDock = nullptr;
    QTreeWidget* mPhaseInfo = nullptr;
    QDockWidget* mSarMetadataDock = nullptr;
    SarMetadataPanel* mSarMetadataPanel = nullptr;

signals:
    /// Emitted when the user selects a SAR product file to open.
    void sarProductOpenRequested(const QString& path);

private slots:
    void onActionHelpTriggered();
    void onUndoActionTriggered();
    void onRedoActionTriggered();
    void onSearchEditorEditingFinished();
    void onShowAnnotationDialog();

protected:
    void closeEvent(QCloseEvent* closeEvent) override;

private:
    QLineEdit* mSearchEditor = nullptr;
    ApplicationController* mAppController = nullptr;

    // ── Ribbon 控件 (影像配准页) ──
    QToolButton* mBtnMaster = nullptr;
    QToolButton* mBtnSlave = nullptr;
    QLabel* mLblMasterInfo = nullptr;
    QLabel* mLblSlaveInfo = nullptr;
    RegistrationParams mRegParams;
    InterferogramParams mIfgParams;
    QSpinBox* mIfgRgSpin = nullptr;
    QSpinBox* mIfgAzSpin = nullptr;
    void applyIfgParamsToRibbon(const InterferogramParams& p);

    // ── Ribbon 控件 (滤波与解缠页) ──
    QComboBox* mFilterMethodCombo = nullptr;
    QDoubleSpinBox* mFilterAlphaSpin = nullptr;
    QSpinBox* mFilterWinSpin = nullptr;
    QComboBox* mSolver646 = nullptr;
    QComboBox* mUnwrapMethodCombo = nullptr;
    QDoubleSpinBox* mCohSpin = nullptr;
    QComboBox* mFilterPolCombo = nullptr; // 极化选择 (单次运行处理一个极化)
    QLabel* mFilterProductLabel = nullptr;
    FilterUnwrapParams mFilterUnwrapParams;
    FilterUnwrapParams collectFilterUnwrapParams() const;
    void applyFilterUnwrapParamsToRibbon(const FilterUnwrapParams& p);

signals:
    /// 用户触发配准执行 (携带打包好的参数)
    void registrationRunRequested(const RegistrationParams& params);
    /// 用户触发基线快速估算
    void baselineEstimateRequested();
    void interferogramRunRequested(const InterferogramParams& params);
    /// 用户触发滤波+解缠链 (Product 驱动: 携带干涉产品 id)
    void cancelFilterUnwrap();
    void filterUnwrapRunRequested(const FilterUnwrapParams& params);
};

#endif // MAINWINDOW_H
