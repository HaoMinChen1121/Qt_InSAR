#ifndef BURSTEXTRACTDIALOG_H
#define BURSTEXTRACTDIALOG_H

#include <QDialog>
#include "dataaccess/BurstInfo.h"
#include "domain/QsarProduct.h"
#include "domain/SarSensorInfo.h"

#include <QVector>
#include <QString>

class QComboBox;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QCheckBox;
class QLabel;
class QCloseEvent;
class ISarProduct;

// ═══════════════════════════════════════════════════════════
//  Burst 提取工具对话框 (非破坏性: 源只读, 只写独立输出)
//  三种源: SAFE ZIP / .SAFE 目录 / registered .qsar 产品
// ═══════════════════════════════════════════════════════════
class BurstExtractDialog : public QDialog
{
    Q_OBJECT
public:
    explicit BurstExtractDialog(QWidget* parent = nullptr);
    ~BurstExtractDialog() override;

protected:
    void closeEvent(QCloseEvent* e) override;

private slots:
    void browseSource();
    void browseOutput();
    void loadSource();
    void onSwathPolChanged();
    void selectAllBursts();
    void clearBurstSelection();
    void startExtract();

private:
    struct LoadedBand {
        QString swath;
        QString pol;
        QString rasterPath;
        QString date;               // 采集日期 yyyyMMdd (命名用, 可为空)
        QVector<BurstInfo> bursts;
        // 配准上下文 (随 sidecar 落盘, BurstExtractProduct 还原产品用)
        SarSensorInfo sensorInfo;
        QList<OrbitStateVector> orbitVectors;
        QString orbitDirection;
        QString source;             // "SAFE" / "registered_qsar"
        double steeringRate = 0.0;
    };

    QVector<LoadedBand> loadFromSafe(const QString& path, QString* err);
    QVector<LoadedBand> loadFromQsar(const QString& path, QString* err);
    QVector<int> checkedBurstIndices() const;
    void setRunning(bool running);

    // 输入页
    QComboBox*   mSourceType = nullptr;
    QLineEdit*   mSourcePath = nullptr;
    QPushButton* mLoadBtn    = nullptr;
    QComboBox*   mSwathCombo = nullptr;
    QComboBox*   mPolCombo   = nullptr;
    QTableWidget* mBurstTable = nullptr;
    QLineEdit*   mRolePrefix = nullptr;

    // 输出页
    QLineEdit*   mOutputDir  = nullptr;
    QCheckBox*   mOverwrite  = nullptr;
    QLabel*      mStatus     = nullptr;
    QPushButton* mRunBtn     = nullptr;

    // 状态
    QVector<LoadedBand> mBands;
    ISarProduct* mProduct = nullptr;   // SAFE 源 (对话框持有)
    bool mRunning = false;
};

#endif // BURSTEXTRACTDIALOG_H
