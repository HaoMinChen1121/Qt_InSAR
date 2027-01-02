#pragma once
#include "domain/SarProduct.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStringList>

namespace bandStyle {
// Only show scalar diagnostics recorded by the writer. Missing values are
// unknown, not zero. Never silently borrow a sibling product's report.
inline QString qualityText(const platform7::SarProduct &p) {
  if (!p.error.isEmpty())
    return p.error;
  QStringList lines;
  auto field = [&](QString key, QString text) {
    if (!text.isEmpty())
      lines << key + "  " + text;
  };
  field("卫星", p.sensor);
  field("产品", p.type);
  field("坐标域", p.domain);
  field("版本", p.metadata.version);
  field("频率组", p.metadata.frequency);
  if (p.metadata.wavelengthM > 0)
    field("波长 (m)", QString::number(p.metadata.wavelengthM, 'g', 10));
  for (const auto &b : p.bands) {
    field(b.polarization + " " + b.role,
          QFileInfo(b.file).fileName() + "  " + b.unit);
  }
  field("质量报告", p.report);
  if (p.report.isEmpty())
    return (lines << "无质量报告记录").join("\n");
  QFileInfo fi(p.report);
  const QString base = QFileInfo(p.manifest).canonicalPath();
  QFile f(p.report);
  if (base.isEmpty() || !fi.isFile() ||
      (!fi.canonicalPath().startsWith(base + "/") && fi.canonicalPath() != base) ||
      fi.size() > 32 * 1024 * 1024 || !f.open(QIODevice::ReadOnly)) {
    lines << "报告缺失、超出产品目录、超过 32 MiB 或不可读取";
    return lines.join("\n");
  }
  auto doc = QJsonDocument::fromJson(f.read(32 * 1024 * 1024));
  if (!doc.isObject())
    return (lines << "报告格式错误").join("\n");
  auto qa = doc.object();
  auto scalar = [&](QString key, QJsonValue value) {
    if (value.isDouble())
      field(key, QString::number(value.toDouble(), 'g', 10));
    if (value.isString())
      field(key, value.toString());
    if (value.isBool())
      field(key, value.toBool() ? "是" : "否");
  };
  auto percent = [&](QString key, QJsonValue value) {
    if (value.isDouble())
      field(key, QString::number(value.toDouble() * 100, 'f', 2) + "%");
  };
  percent("整幅覆盖率", qa["gridCoverage"]);
  percent("候选保留率", qa["candidateRetention"]);
  scalar("算法", qa["algorithm"]);
  scalar("平均相干性", qa["meanCoherence"]);
  scalar("有效像元", qa["validPixels"]);
  scalar("相干阈值", qa["coherenceMin"]);
  scalar("低于阈值", qa["belowThreshold"]);
  scalar("候选排除", qa["excludedPixels"]);
  scalar("视数来源", qa["looksSource"]);
  scalar("采用视数", qa["looksAssumed"]);
  scalar("估计视数", qa["estimatedLooks"]);
  scalar("分块数", qa["tileCount"]);
  scalar("二次细分数", qa["secondSplitCount"]);
  scalar("并行峰值", qa["peakWorkers"]);
  scalar("解缠保留像元", qa["kept"]);
  scalar("弱匹配", qa["weakPairs"]);
  scalar("整周冲突", qa["cycleConflicts"]);
  scalar("回缠 RMS (rad)", qa["rewrapRmseRad"]);
  scalar("耗时 (ms)", qa["elapsedMs"]);
  scalar("垂直基准提示", qa["datumWarning"]);
  scalar("采用增补锚点",
         qa["registrationCheck"].toObject()["adaptive"].toObject()["accepted"]);
  scalar("残差点减少 (%)",
         qa["filterQuality"].toObject()["residueReductionPercent"]);
  return lines.join("\n");
}
} // namespace bandStyle
