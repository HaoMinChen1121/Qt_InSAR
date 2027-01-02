#include "domain/params/ProcessingParameters.h"
#include "ui/Dialogs/Alos69.h"
#include "sensors/ALOS/AlosAudit.h"
#include "sensors/ALOS/AlosFlow.h"
#include "ui/Radar/AlosAspect.h"
#include "ui/Radar/AlosReview.h"
#include "ui/Progress/ComputePanel.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QThread>
#include <QTreeWidget>
#include <QtConcurrent/QtConcurrentRun>
#include <memory>
namespace alosui {
bool metadata(QTreeWidget *tree, QString path) {
  auto root = stage::read(QFileInfo(path).dir().filePath("alos.qsar"));
  auto m = root["alos"].toObject();
  if (!tree || m.isEmpty())
    return false;
  tree->clear();
  auto add = [&](QString k, QString t) {
    auto item = new QTreeWidgetItem(tree, QStringList{k, t});
    item->setToolTip(1, t);
  };
  add("产品", m["title"].toString());
  add("坐标", "雷达行列");
  add("文件", path);
  add("轨道模型", m.contains("geometry") ? "右视 · 零多普勒近似"
                                         : m["geometryWarning"].toString());
  auto scale = spacing(m);
  if (scale.range > 0) {
    add("地距采样估计 (m)", QString::number(scale.range, 'f', 3));
    add("方位采样估计 (m)", QString::number(scale.azimuth, 'f', 3));
    add("显示高宽比系数", QString::number(scale.ratio(), 'f', 5));
  } else
    add("显示比例", "几何不可用，按原始行列显示");
  auto geo = m["geometry"].toObject();
  if (!geo.isEmpty()) {
    add("首行 UTC", geo["firstLineUTC"].toString());
    add("波长 (m)", QString::number(geo["wavelength"].toDouble(), 'g', 10));
    add("斜距采样 (m)", QString::number(geo["dr"].toDouble()));
    add("轨道向量数", QString::number(geo["orbit"].toArray().size()));
  }
  auto report = stage::read(QFileInfo(path).dir().filePath("report.json"));
  if (report["terrainEvaluated"].toInt() > 0)
    add("地形梯度关联提示 / 可评估块",
        QString("%1 / %2")
            .arg(report["terrainCorrelationFlags"].toInt())
            .arg(report["terrainEvaluated"].toInt()));
  auto reg = report["registrationCheck"].toObject();
  if (!reg.isEmpty()) {
    add("配准检查匹配数", QString("%1 / %2")
                              .arg(reg["matched"].toInt())
                              .arg(reg["attempted"].toInt()));
    if (reg.contains("rangeRmsPx"))
      add("距离 / 方位检查 RMS (px)",
          QString("%1 / %2")
              .arg(reg["rangeRmsPx"].toDouble(), 0, 'f', 3)
              .arg(reg["azimuthRmsPx"].toDouble(), 0, 'f', 3));
  }
  if (report.contains("cycleAudit"))
    add("闭合复核 / 未解决", QString("%1 / %2")
                                 .arg(report["reconciledCycles"].toInt())
                                 .arg(report["cycleConflicts"].toInt()));
  auto ml = report["multilookQuality"].toObject();
  if (ml.contains("oneAxisCorrected"))
    add("单方向补偿新增候选", QString::number(ml["oneAxisCrossings"].toInt()));
  if (ml.contains("slopeCorrected")) {
    add("趋势补偿像元", QString::number(ml["slopeCorrected"].toInt()));
    add("补偿后新增候选", QString::number(ml["thresholdCrossings"].toInt()));
  }
  if (ml.contains("meanCoherence")) {
    add("多视平均相干性",
        QString::number(ml["meanCoherence"].toDouble(), 'f', 4));
    add("多视支撑不足", QString::number(ml["insufficientSupport"].toInt()));
  }
  if (report.contains("adaptiveGoldstein"))
    add("滤波模式", report["adaptiveGoldstein"].toBool() ? "自适应 Goldstein"
                                                         : "固定 Goldstein");
  if (report.contains("powerSource"))
    add("功率来源", report["powerSource"].toString());
  if (report.contains("componentCost"))
    add("可靠域代价阈值", QString::number(report["componentCost"].toInt()));
  if (report.contains("slowestSolve")) {
    auto slow = report["slowestSolve"].toObject();
    if (slow.contains("taskIndex"))
      add("最慢任务编号", QString::number(slow["taskIndex"].toInt()));
    add("最慢父块位置 / 中位耗时比",
        QString("R%1 C%2 · %3 s / %4 倍")
            .arg(slow["row"].toInt())
            .arg(slow["column"].toInt())
            .arg(slow["solverStageMs"].toDouble() / 1000, 0, 'f', 1)
            .arg(report["maxToMedianSolve"].toDouble(), 0, 'f', 2));
  }
  if (report["powerFallback"].toBool())
    add("相干性回退", "缺少功率栅格，使用原始相干性均值");
  auto scopeQA = report["filterCandidateScope"].toObject();
  if (!scopeQA.isEmpty())
    add(QString("候选残差点 (≥%1)").arg(scopeQA["threshold"].toDouble()),
        QString("%1 → %2")
            .arg(scopeQA["residuesBefore"].toInt())
            .arg(scopeQA["residues"].toInt()));
  auto fq = report["filterQuality"].toObject();
  if (fq.contains("fineRejected"))
    add("细尺度回退 / 提议", QString("%1 / %2")
                                 .arg(fq["fineRejected"].toInt())
                                 .arg(fq["fineProposed"].toInt()));
  if (fq.contains("fineWindow"))
    add("细尺度边长 / 平均权重",
        QString("%1 / %2")
            .arg(fq["fineWindow"].toInt())
            .arg(fq["meanFineWeight"].toDouble(), 0, 'f', 3));
  if (fq.contains("residuesBefore"))
    add("滤波前后残差点", QString("%1 → %2")
                              .arg(fq["residuesBefore"].toInt())
                              .arg(fq["residuesAfter"].toInt()));
  if (report.contains("coherenceSource"))
    add("相干性来源", report["coherenceSource"].toString());
  if (report.contains("solverUnlabelledCore")) {
    add("求解器未标记像元",
        QString::number(report["solverUnlabelledCore"].toInt()));
    add("小域剔除像元", QString::number(report["smallCoreRemoved"].toInt()));
    add("其他排除像元",
        QString::number(report["unclassifiedExcludedCore"].toInt()));
    if (report.contains("splitParentCount"))
      add("二维细分父块数",
          QString::number(report["splitParentCount"].toInt()));
    if (report.contains("recoveredCore"))
      add("可靠域邻域补充", QString::number(report["recoveredCore"].toInt()));
    if (report.contains("extraTileRows") &&
        !report.contains("splitParentCount"))
      add("困难区加密行数", QString::number(report["extraTileRows"].toInt()));
    if (!report["exclusionCountsMatch"].toBool())
      add("统计警告", "排除原因合计不一致");
  }
  if (report.contains("gridCoverage")) {
    auto reasons = report["reasonCounts"].toArray();
    if (reasons.size() == 7) {
      add("输入无效像元", QString::number(reasons.at(1).toInt()));
      add("候选未保留像元", QString::number(reasons.at(5).toInt()));
      int eligible = reasons.at(5).toInt() + reasons.at(6).toInt();
      if (eligible)
        add("候选保留率",
            QString::number(100. * reasons.at(6).toInt() / eligible, 'f', 2) +
                "%");
    }
    if (report.contains("maxComponents")) {
      add("分块边长上限",
          QString::number(report["maxCore"].toInt()) +
              (report["adaptiveGrid"].toBool() ? "（自动）" : "（手动）"));
      add("单块域上限 / 最小面积", QString("%1 / %2")
                                       .arg(report["maxComponents"].toInt())
                                       .arg(report["minimumPixels"].toInt()));
      add("达到上限的分块", QString::number(report["atLimitTiles"].toInt()));
      add("最大域占有效像元",
          QString::number(100. * report["largestRegionShareOfKept"].toDouble(),
                          'f', 2) +
              "%");
      if (report.contains("reportedTruncatedRegionsWithHalo"))
        add("截断域数（含重叠）",
            QString::number(
                report["reportedTruncatedRegionsWithHalo"].toInt()));
    }
    auto tiles = report["tileTiming"].toArray();
    if (!tiles.isEmpty()) {
      auto group = new QTreeWidgetItem(
          tree, QStringList{"分块质量", "保留率 / 残差密度 / 耗时"});
      for (auto value : tiles) {
        auto t = value.toObject(), s = t["coreScope"].toObject();
        auto pct = [](int a, int b) {
          return b ? QString::number(100. * a / b, 'f', 2) + "%" : QString("—");
        };
        auto label =
            QString("R%1 C%2").arg(t["row"].toInt()).arg(t["column"].toInt());
        auto summary = QString("%1 / %2 / %3 s")
                           .arg(pct(t["kept"].toInt(), s["pixels"].toInt()))
                           .arg(pct(s["residues"].toInt(), s["cells"].toInt()))
                           .arg(t["totalMs"].toDouble() / 1000., 0, 'f', 1);
        auto item = new QTreeWidgetItem(group, QStringList{label, summary});
        item->setToolTip(1, summary + "\n" +
                                QString::fromUtf8(QJsonDocument(t).toJson()));
      }
    }
    add("整幅解缠有效率",
        QString::number(report["gridCoverage"].toDouble() * 100, 'f', 2) + "%");
    add("相干阈值未通过", QString::number(report["belowThreshold"].toInt()));
    add("无可靠域分块", QString::number(report["noComponentTiles"].toInt()));
    add("候选不足分块", QString::number(report["fewEligibleTiles"].toInt()));
    add("整周冲突", QString::number(report["cycleConflicts"].toInt()));
  }
  if (report["baseFitReused"].toBool()) {
    add("DEM 预检覆盖率",
        QString::number(100 * report["preflightFraction"].toDouble(), 'f', 2) +
            "%");
    add("初始高程 (m)", QString::number(report["initialDEM"].toDouble()));
    add("高程基准", report["datum"].toString());
  }
  if (!report["datumWarning"].toString().isEmpty())
    add("高程核查", report["datumWarning"].toString());
  if (report.contains("registrationCheck")) {
    auto a = report["registrationCheck"].toObject()["adaptive"].toObject();
    add("增补锚点提议 / 采用",
        QString::number(a["newAnchors"].toInt()) +
            (a["accepted"].toBool() ? " / 是" : " / 否"));
  }
  for (auto entry : report["coherenceBins"].toArray()) {
    auto b = entry.toObject();
    add(QString("相干档下界 %1 保留/输入")
            .arg(b["lower"].toDouble(), 0, 'f', 2),
        QString("%1 / %2").arg(b["kept"].toInt()).arg(b["finite"].toInt()));
  }
  for (auto key : {"reviewCount",
                   "secondSplitCount",
                   "estimatedLooks",
                   "looksSource",
                   "validFraction",
                   "overlapPixels",
                   "localAnchors",
                   "rootFailures",
                   "bracketRoots",
                   "validPixels",
                   "meanCoherence",
                   "fitRmsPx",
                   "inliers",
                   "phaseReference",
                   "snaphuRewrapRMSE",
                   "looksAssumed",
                   "tileCount",
                   "peakWorkers",
                   "resumedTiles",
                   "retries",
                   "tileRows",
                   "tileColumns",
                   "halo",
                   "regions",
                   "weakPairs",
                   "cycleConflicts"})
    if (report.contains(key))
      add(key, report[key].toVariant().toString());
  add("质量报告", QFileInfo(path).dir().filePath("report.json"));
  for (auto i = m.begin(); i != m.end(); ++i)
    if (!i.value().isObject())
      add(i.key(), i.value().toVariant().toString());
  return true;
}
QString open(QWidget *owner, bool process) {
  static QPointer<compute::Monitor> running;
  if (running && !running->job->finished) {
    running->showNormal();
    running->raise();
    return {};
  }
  alosflow::Job j;
  QSettings settings;
  auto last = settings.value("alos1/last").toString();
  if (!process) {
    j.a = QFileDialog::getOpenFileName(owner, "初代 ALOS PALSAR L1.1",
                                       settings.value("alos1/input").toString(),
                                       "ALOS-1 (*.zip *.ZIP)");
    if (j.a.isEmpty())
      return {};
    settings.setValue("alos1/input", QFileInfo(j.a).absolutePath());
    j.parent = QFileDialog::getExistingDirectory(
        owner, "选择复数缓存与产品输出父目录",
        settings.value("alos1/out", QFileInfo(j.a).absolutePath()).toString());
    if (j.parent.isEmpty())
      return {};
  } else {
    QDialog d(owner);
    d.setWindowTitle("ALOS-1 PALSAR · InSAR 试验");
    d.resize(640, 320);
    QFormLayout l(&d);
    QComboBox task, pol;
    task.addItems({"双景配准与干涉图 · 两份 SLC", "Goldstein 滤波 · IFG",
                   "SNAPHU 整景自动分块解缠 · FILTERED", "地理编码 · UNW",
                   "复用常高 IFG · DEM 差分"});
    pol.addItems({"HH", "HV"});
    l.addRow("处理阶段", &task);
    auto path = [&](QString title, QString initial, int mode) {
      auto w = new QWidget(&d);
      auto row = new QHBoxLayout(w);
      row->setContentsMargins(0, 0, 0, 0);
      auto e = new QLineEdit(initial, w);
      auto button = new QPushButton("浏览", w);
      row->addWidget(e);
      row->addWidget(button);
      QObject::connect(button, &QPushButton::clicked, &d, [=, &d] {
        auto f = mode == 2
                     ? QFileDialog::getExistingDirectory(&d, title, e->text())
                     : QFileDialog::getOpenFileName(
                           &d, title, e->text(),
                           mode ? "DEM (*.tif *.tiff)" : "ALOS-1 (alos.qsar)");
        if (!f.isEmpty())
          e->setText(f);
      });
      l.addRow(title, w);
      return e;
    };
    auto a = path("输入 / 主景", last, 0), b = path("辅景", "", 0),
         dem = path("DEM（米，默认椭球高）", "", 1),
         geoid = path("正高转换用 N 格网（米）", "", 1),
         out = path("输出父目录", settings.value("alos1/out").toString(), 2);
    l.addRow("极化", &pol);
    QComboBox scope, search;
    scope.addItems(
        {"中心 2048 × 2048", "整景（全景）· 主景完整范围", "自定义选区"});
    search.addItems({"48", "96", "192", "384"});
    search.setToolTip(
        "配准拟合失败时，若初始半径小于 192，将自动扩大至 192 像元重试一次。");
    l.addRow("配准范围", &scope);
    l.addRow("搜索半径（像元）", &search);
    QLineEdit roi, seed("0 0");
    roi.setPlaceholderText("从 0 起算，输入列 行 宽 高");
    QCheckBox autoLooks("按双景相关估算有效视数（试验，缺失时用下方值）");
    QCheckBox manual("手动初值，仅配准与干涉，保留平地和地形相位");
    QDoubleSpinBox height, alpha, threshold, looks;
    height.setRange(-500, 9000);
    alpha.setRange(0, 1);
    alpha.setValue(.6);
    threshold.setRange(0, 1);
    threshold.setValue(.3);
    looks.setRange(1, 1000);
    looks.setValue(10);
    QComboBox patch;
    patch.addItems({"32", "64", "128"});
    l.addRow("列 行 宽 高", &roi);
    height.setValue(1500);
    l.addRow("基础配准参考椭球高（米）", &height);
    QComboBox gridMode;
    gridMode.addItems({"沿用干涉图多视参数", "原始分辨率 1 × 1",
                       "复数多视 1 × 5", "复数多视 2 × 10"});
    l.addRow("滤波输入格网", &gridMode);
    QSpinBox rx, ay;
    for (auto box : {&rx, &ay})
      box->setRange(1, 32);
    l.addRow("距离向多视", &rx);
    l.addRow("方位向多视", &ay);
    l.addRow(&manual);
    l.addRow("辅减主 Δ列 Δ行", &seed);
    QCheckBox adaptiveFilter("按局部相干性调节 Goldstein 强度"),
        powerCoherence("多视采用双景功率归一化（缺功率时从主景重建）");
    QCheckBox terrainSlope("双景功率多视时补偿条纹趋势"),
        multi("自适应模式融合双尺度（FFT ≥16）");
    terrainSlope.setChecked(true);
    multi.setChecked(true);
    auto scales = new QHBoxLayout;
    scales->addWidget(&terrainSlope);
    scales->addWidget(&multi);
    l.addRow(scales);
    adaptiveFilter.setChecked(true);
    powerCoherence.setChecked(true);
    l.addRow(&adaptiveFilter);
    l.addRow(&powerCoherence);
    l.addRow("滤波强度", &alpha);
    l.addRow("FFT 边长", &patch);
    l.addRow("相干阈值", &threshold);
    l.addRow(&autoLooks);
    l.addRow("有效视数（假设值）", &looks);
    QComboBox tile, halo, workers;
    workers.addItem("自动（最多 16）", 16);
    for (int n = 1; n < 16; ++n)
      workers.addItem(QString("最多 %1").arg(n), n);
    workers.setToolTip(
        "缓存及并行上限见工具 → 计算资源设置。自动模式默认初始最多 4 "
        "个进程，按 CPU 负载和可选内存保护调节。选 1 可做串行对照。");
    tile.addItem("自动（1024–2048）", 0);
    for (int n : {512, 1024, 1280, 1536, 2048, 3072, 4096})
      tile.addItem(QString::number(n), n);
    halo.addItems({"32", "64", "128", "256"});
    halo.setCurrentText("128");
    auto layout = new QHBoxLayout;
    layout->addWidget(&tile);
    layout->addWidget(&halo);
    layout->addWidget(&workers);
    l.addRow("块边长 / 单侧重叠 / 并行", layout);
    tile.setToolTip("自动按影像尺寸和并行名额均分，优先求解残差密集的分块。");
    QComboBox limit, area, cost;
    cost.addItems({"300", "250", "350"});
    cost.setToolTip(
        "300 为标准值，250 放宽连通约束，可能引入整周错误，350 更严格");
    l.addRow("SNAPHU 可靠域代价阈值", &cost);
    limit.addItems({"256", "1024", "4096"});
    limit.setCurrentText("4096");
    area.addItems({"50", "100", "200", "500"});
    area.setCurrentText("100");
    area.setToolTip("调小可保留更多小区域。独立区域间可能存在未知整周偏移。");
    auto controls = new QHBoxLayout;
    controls->addWidget(&limit);
    controls->addWidget(&area);
    l.addRow("每块连通域上限 / 最小像元数", controls);
    halo.setToolTip("每块向相邻区域扩展的像元数，最多为块边长的四分之一。");
    auto update = [&] {
      int t = task.currentIndex();
      b->parentWidget()->setEnabled(!t);
      scope.setEnabled(!t);
      search.setEnabled(!t);
      roi.setEnabled(!t && scope.currentIndex() == 2);
      if (scope.currentIndex() != 2) {
        roi.clear();
        QJsonObject meta;
        if (a->text().endsWith(".qsar", Qt::CaseInsensitive))
          meta = stage::read(a->text())["alos"].toObject();
        int w = meta["width"].toInt(), h = meta["height"].toInt();
        if (!t && w > 0 && h > 0) {
          int x = scope.currentIndex() ? w : std::min(2048, w),
              y = scope.currentIndex() ? h : std::min(2048, h);
          roi.setPlaceholderText(QString("%1 %2 %3 %4")
                                     .arg((w - x) / 2)
                                     .arg((h - y) / 2)
                                     .arg(x)
                                     .arg(y));
        } else
          roi.setPlaceholderText(t ? "沿用输入范围" : "请选择主景 alos.qsar");
      } else
        roi.setPlaceholderText("从 0 起算，输入列 行 宽 高");
      manual.setEnabled(!t);
      seed.setEnabled(!t && manual.isChecked());
      dem->parentWidget()->setEnabled(t == 3 || t == 4 ||
                                      (!t && !manual.isChecked()));
      height.setEnabled(!t && !manual.isChecked());
      geoid->parentWidget()->setEnabled(
          (t == 4 || (!t && !manual.isChecked())) && !dem->text().isEmpty());
      rx.setEnabled(!t || t == 4);
      ay.setEnabled(!t || t == 4);
      gridMode.setEnabled(t == 1);
      terrainSlope.setEnabled(t == 1);
      multi.setEnabled(t == 1);
      adaptiveFilter.setEnabled(t == 1);
      powerCoherence.setEnabled(t == 1);
      alpha.setEnabled(t == 1);
      patch.setEnabled(t == 1);
      tile.setEnabled(t == 2);
      cost.setEnabled(t == 2);
      limit.setEnabled(t == 2);
      area.setEnabled(t == 2);
      workers.setEnabled(t == 2);
      halo.setEnabled(t == 2);
      autoLooks.setEnabled(t == 2);
      looks.setEnabled(t == 2);
      threshold.setEnabled(t == 2);
    };
    QObject::connect(&task, QOverload<int>::of(&QComboBox::currentIndexChanged),
                     &d, update);
    QObject::connect(&scope,
                     QOverload<int>::of(&QComboBox::currentIndexChanged), &d,
                     update);
    QObject::connect(a, &QLineEdit::textChanged, &d, update);
    QObject::connect(&manual, &QCheckBox::toggled, &d, update);
    QObject::connect(dem, &QLineEdit::textChanged, &d, update);
    task.setCurrentIndex(std::max(
        0, QStringList{"ALOS1_SLC", "ALOS1_IFG", "ALOS1_FILTERED", "ALOS1_UNW"}
               .indexOf(stage::read(last)["productType"].toString())));
    update();
    QPushButton audit("按 ALOS_7.csv 核验七景 ZIP 与轨道（只读）");
    l.addRow(&audit);
    QPushButton compare("检查输入 IFG · 控制点残差与 DEM 卷帘");
    l.addRow(&compare);
    QObject::connect(&compare, &QPushButton::clicked, &d, [&]() {
      try {
        review(&d, a->text().trimmed());
      } catch (const std::exception &e) {
        QMessageBox::warning(&d, "检查", QString::fromUtf8(e.what()));
      }
    });
    QObject::connect(&audit, &QPushButton::clicked, &d, [&] {
      auto csv = QFileDialog::getOpenFileName(&d, "选择随包 tests/ALOS_7.csv",
                                              {}, "CSV (*.csv)");
      if (csv.isEmpty())
        return;
      auto folder = QFileDialog::getExistingDirectory(
          &d, "选择七个原始 ZIP 所在目录",
          settings.value("alos1/input").toString());
      if (folder.isEmpty())
        return;
      auto dest = QFileDialog::getSaveFileName(
          &d, "保存核验报告", QDir(folder).filePath("alos7_check.json"),
          "JSON (*.json)");
      if (dest.isEmpty())
        return;
      if (!dest.endsWith(".json", Qt::CaseInsensitive)) {
        QMessageBox::warning(&d, "核验", "请选择 JSON 文件名");
        return;
      }
      j.task = 5;
      j.a = csv;
      j.b = folder;
      j.parent = dest;
      d.accept();
    });
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    l.addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &d,
                     &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &d, [&] {
      auto parse = [](QString s, int n) {
        QVector<int> v;
        for (auto x : s.simplified().split(' ')) {
          bool ok;
          int z = x.toInt(&ok);
          if (ok)
            v.append(z);
          else
            return QVector<int>();
        }
        return v.size() == n ? v : QVector<int>();
      };
      j.task = task.currentIndex() == 4 ? 6 : task.currentIndex() + 1;
      j.geoid = geoid->isEnabled() ? geoid->text().trimmed() : QString();
      j.filterGrid = gridMode.currentIndex();
      j.rangeLooks = rx.value();
      j.azLooks = ay.value();
      j.a = a->text().trimmed();
      j.b = b->text().trimmed();
      j.parent = out->text().trimmed();
      j.pol = pol.currentText();
      j.dem = dem->isEnabled() ? dem->text().trimmed() : QString();
      j.manual = j.task == 1 && manual.isChecked();
      j.height = height.value();
      j.terrainSlope = terrainSlope.isChecked();
      j.multi = multi.isChecked();
      j.adaptiveFilter = adaptiveFilter.isChecked();
      j.strictPower = true;
      j.componentCost = cost.currentText().toInt();
      j.powerCoherence = powerCoherence.isChecked();
      parameters::commonAlos({{"alpha",alpha.value()},{"window",patch.currentText().toInt()},
          {"threshold",threshold.value()},{"looks",looks.value()},{"minArea",area.currentText().toInt()}}, j.alpha, j.patch, j.threshold, j.looks, j.minArea);
      j.autoLooks = autoLooks.isChecked();
      j.workers = workers.currentData().toInt();
      j.tile = tile.currentData().toInt();
      j.halo = halo.currentText().toInt();
      j.maxRegions = limit.currentText().toInt();
      if (j.task == 3 && j.tile && j.halo > j.tile / 4) {
        QMessageBox::warning(&d, "解缠",
                             "单侧重叠不能超过解缠块边长的四分之一。");
        return;
      }
      if (j.task == 1) {
        j.fullScene = scope.currentIndex() == 1;
        j.radius = search.currentText().toInt();
        j.roi = {};
        if (scope.currentIndex() == 2) {
          auto v = parse(roi.text(), 4);
          if (v.isEmpty() || v[2] < 128 || v[3] < 128) {
            QMessageBox::warning(&d, "选区", "请输入列 行 宽 高，边长至少 128");
            return;
          }
          j.roi = QRect(v[0], v[1], v[2], v[3]);
        }
        if (j.manual) {
          auto v = parse(seed.text(), 2);
          if (v.isEmpty()) {
            QMessageBox::warning(&d, "偏移", "请输入两个整数");
            return;
          }
          j.seed = QPoint(v[0], v[1]);
        }
      }
      d.accept();
    });
    if (!d.exec())
      return {};
  }
  if (j.task != 5)
    settings.setValue("alos1/out", j.parent);
  std::atomic_bool stop{false};
  // Even an unshown QProgressDialog can show itself on its force timer.
  std::unique_ptr<QProgressDialog> bar;
  // The caller owns the project and is still on the stack during background
  // work.
  struct CloseGuard : QObject {
    bool eventFilter(QObject *, QEvent *e) override {
      if (e->type() != QEvent::Close)
        return false;
      e->ignore();
      return true;
    }
  } guard;
  if (j.task == 3 && owner)
    owner->window()->installEventFilter(&guard);
  auto live = std::make_shared<compute::Live>();
  if (j.task == 3) {
    live->sensor = "ALOS-1";
    running = new compute::Monitor(live);
    running->show();
  } else {
    bar = std::make_unique<QProgressDialog>(
        j.task == 1 ? "ALOS-1 · 配准与干涉图生成" : "ALOS-1 · 正在处理", "取消",
        0, 0, owner);
    bar->setWindowModality(Qt::ApplicationModal);
    bar->setAutoClose(false);
    QObject::connect(bar.get(), &QProgressDialog::canceled, bar.get(),
                     [&] { stop = true; });
    bar->show();
  }
  std::atomic_int pct{-1};
  QString err;
  auto future = QtConcurrent::run([&]() -> QString {
    try {
      compute::Bind binding(j.task == 3 ? live.get() : nullptr);
      if (j.task == 5) {
        auto report = alosaudit::check(j.a, j.b, stop, [&](int n) { pct = n; });
        if (!stop)
          stage::save(j.parent, report);
        return {};
      }
      return alosflow::run(j, stop, [&](int n) { pct = n; });
    } catch (const std::exception &e) {
      err = QString::fromUtf8(e.what());
      return {};
    }
  });
  while (!future.isFinished()) {
    QApplication::processEvents();
    if (live->cancel)
      stop = true;
    if (bar && pct >= 0 && !stop) {
      bar->setMaximum(100);
      bar->setValue(std::min(99, pct.load()));
    }
    QThread::msleep(30);
  }
  if (live->cancel)
    stop = true;
  live->finished = true;
  auto result = future.result();
  bar.reset();
  if (!err.isEmpty() && !stop)
    QMessageBox::warning(owner, "ALOS-1", err);
  if (j.task == 5 && err.isEmpty() && !stop) {
    auto r = stage::read(j.parent);
    QMessageBox::information(owner, "七景核验",
                             QString("通过 %1 / 7，缺失 %2。详见 %3")
                                 .arg(r["passed"].toInt())
                                 .arg(r["missing"].toInt())
                                 .arg(j.parent));
  }
  if (!result.isEmpty() && j.task != 4)
    settings.setValue("alos1/last", result);
  return result;
}
} // namespace alosui
