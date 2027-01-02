#include "ui/mainwindow.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QTreeWidget>
#include "products/Stage.h"
#include "ui/Metadata/LosLegend.h"

void MainWindow::showAsfMetadata(const QString& path)
{
    const QFileInfo file(path);
    asfBand = path;
    auto dir = file.dir();
    auto key = file.completeBaseName().toLower();
    auto q = QDir(asfPath) == dir && !asfStats.isEmpty()
                 ? asfStats
                 : stage::read(dir.filePath("asfdiagnostic_quality.json"));
    losLegend->band = key;
    losLegend->limit = key == "difference_mm" ? q["thresholdMm"].toDouble(2) : 35;
    losLegend->update();
    mPhaseInfo->clear();
    auto group = [&](QString title) {
        auto n = new QTreeWidgetItem(mPhaseInfo, QStringList{title});
        n->setFirstColumnSpanned(true);
        n->setExpanded(true);
        return n;
    };
    auto root = group("ASF 差异诊断 · 本地减 ASF");
    auto add = [&](QString k, QString v) {
        auto item = new QTreeWidgetItem(root, QStringList{k, v});
        item->setToolTip(1, v);
    };
    add("当前波段", file.fileName());
    add("极化", q["polarization"].toString());
    for (auto kv : QStringList{"配对像元|paired", "共同参考|commonReferencePixels", "Bias mm|biasMm",
                               "MAE mm|maeMm", "RMSE mm|rmseMm", "绝对差 P95 mm|p95AbsMm", "峰值 mm|maxAbsMm",
                               "阈值 mm|thresholdMm", "超限像元|anomalies", "超限面积 km²|areaKm2",
                               "斑块|patches", "候选|candidates", "整周 mm|periodMm"}) {
        auto k = kv.section('|', 1, 1);
        auto raw = q[k].toDouble();
        bool integer =
            QStringList{"paired", "commonReferencePixels", "anomalies", "patches", "candidates"}.contains(k);
        add(kv.section('|', 0, 0), QString::number(raw, 'f', integer ? 0 : k == "periodMm" ? 5 : 4));
        root->child(root->childCount() - 1)->setToolTip(1, QString::number(raw, 'g', 17));
    }
    auto bins = q["levels"].toArray();
    if (bins.size() == 7) {
        root = group("绝对差 mm · 像元 / km² / 占比");
        int j = 0;
        for (QString k :
             QStringList{"[0, 0.5]", "(0.5, 1]", "(1, 2]", "(2, 5]", "(5, 10]", "(10, 20]", "> 20"}) {
            int n = bins.at(j++).toInt();
            add(k, QString("%1 / %2 / %3%")
                       .arg(n)
                       .arg(n * q["pixelAreaKm2"].toDouble(), 0, 'f', 4)
                       .arg(100. * n / qMax(1, q["paired"].toInt()), 0, 'f', 6));
        }
    }
    root = group("分组 · 样本数 / RMSE mm");
    auto g = q["groups"].toObject();
    for (auto k : g.keys()) {
        auto v = g[k].toObject();
        add(k.startsWith("grade_") ? "可靠等级 " + k.section('_', -1) : k,
            QString("%1 / %2").arg(v["pixels"].toInt()).arg(v["rmseMm"].toDouble(), 0, 'f', 4));
        if (v.contains("ratePct"))
            add("等级 " + k.section('_', -1) + " 超限",
                QString("%1 / %2%").arg(v["excess"].toInt()).arg(v["ratePct"].toDouble(), 0, 'f', 4));
    }
}
