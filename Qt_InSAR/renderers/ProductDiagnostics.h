#pragma once
#include "products/ProductReader.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStringList>

namespace bandStyle {
struct Report {
  QJsonObject data;
  QString error;
};

// Resolve the file itself, including any final symlink. Never follow a
// manifest's report link out of the product directory.
inline Report readReport(QString manifest, QString path) {
  if (path.isEmpty())
    return {};
  constexpr int limit = 32 * 1024 * 1024;
  const auto base = QFileInfo(manifest).absoluteDir().canonicalPath();
  const auto target = QFileInfo(path).canonicalFilePath();
  const auto rel = QDir(base).relativeFilePath(target);
  QFile file(target);
  if (base.isEmpty() || target.isEmpty() || QDir::isAbsolutePath(rel) ||
      rel == ".." || rel.startsWith("../") || !QFileInfo(target).isFile() ||
      file.size() > limit || !file.open(QIODevice::ReadOnly))
    return {{}, "报告缺失、超出产品目录、超过 32 MiB 或不可读取"};
  const auto bytes = file.read(limit + 1);
  if (bytes.size() > limit || file.error() != QFile::NoError)
    return {{}, "报告超过 32 MiB 或不可读取"};
  const auto doc = QJsonDocument::fromJson(bytes);
  if (!doc.isObject())
    return {{}, "报告格式错误"};
  return {doc.object(), {}};
}

using Fields = QVector<QPair<QString, QString>>;
// The library lists every band. A layer inspection only lists its own band.
// Missing values are unknown. A recorded zero remains visible.
inline Fields diagnostics(const platform7::SarProduct &p, const Report &report,
                          const platform7::SarBand &selected = {}) {
  Fields rows;
  auto field = [&](QString key, QString text) {
    if (!text.isEmpty())
      rows.append(qMakePair(key.trimmed(), text));
  };
  field("卫星", p.sensor);
  field("产品", p.type);
  field("坐标域", p.domain);
  field("版本", p.metadata.version);
  field("频率组", p.metadata.frequency);
  if (p.metadata.wavelengthM > 0)
    field("波长 (m)", QString::number(p.metadata.wavelengthM, 'g', 10));
  field("来源", p.metadata.source);
  for (const auto &b : p.bands) {
    if (!selected.file.isEmpty() && b.file != selected.file)
      continue;
    auto label = QFileInfo(b.file).fileName();
    if (!b.unit.isEmpty())
      label += "  " + b.unit;
    if (b.width > 0 && b.height > 0)
      label += QString("  %1 × %2").arg(b.width).arg(b.height);
    field(b.polarization + " " + b.role, label);
  }
  field("质量报告", p.report);
  if (p.report.isEmpty())
    field("质量报告", "无质量报告记录");
  field("报告状态", report.error);
  const auto &qa = report.data;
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
  scalar("整幅覆盖率 (%)", qa["gridCoveragePercent"]);
  scalar("跳过分块", qa["skippedTiles"]);
  scalar("连通域数", qa["regions"]);
  scalar("插值像元", qa["interpolatedPixels"]);
  scalar("参考像元", qa["referencePixels"]);
  scalar("匹配数", qa["registrationCheck"].toObject()["matched"]);
  scalar("多视平均相干性", qa["multilookQuality"].toObject()["meanCoherence"]);
  if (p.type.startsWith("NISAR_")) {
    auto n = p.metadata.nativeFields;
    auto coverage = n["quality"].toObject();
    scalar("相位有效像元", n["valid_pixels"]);
    scalar("覆盖像元", coverage["coverage_pixels"]);
    scalar("覆盖内有效率 (%)", coverage["valid_in_coverage_pct"]);
    scalar("疑似整周跳变边数", n["diagnostics"].toObject()["jump_edge_count"]);
    scalar("LOS 有效像元", n["los_valid_pixels"]);
  }
  return rows;
}

inline QString qualityText(const platform7::SarProduct &p) {
  if (!p.error.isEmpty())
    return p.error;
  QStringList lines;
  for (const auto &row : diagnostics(p, readReport(p.manifest, p.report)))
    lines << row.first + "  " + row.second;
  return lines.join("\n");
}
} // namespace bandStyle
