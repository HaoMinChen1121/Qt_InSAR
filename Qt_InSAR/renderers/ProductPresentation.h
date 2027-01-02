#pragma once
#include "renderers/BandStyle.h"
#include "renderers/ProductDiagnostics.h"
#include <QTreeWidget>

namespace bandStyle {
inline QString legend(QString n) {
  if (n == "domain_status.tif")
    return "0 非候选  1 原始可靠域  2 邻域补充  3 候选排除";
  if (n == "alos_reason.tif")
    return "0 有效  1 主景无效  2 高程缺失  3 未收敛  4 几何异常  5 辅景越界  "
           "6 支撑不足";
  if (n == "slope_risk.tif")
    return "0 未检出  1 叠掩候选  2 阴影候选";
  if (n.contains("_interp_reason"))
    return "1 双线性  2 中心无编号  3 越界  4 邻点无效  5 邻点无编号  6 跨域";
  if (n.contains("_los_reason"))
    return "1 无效  2 低等级  3 无域  4 其他域  5 保留";
  if (n.contains("_los_cycle_candidates"))
    return "1 左邻  2 上邻  3 双向  4 ASF  5 ASF及左邻  6 ASF及上邻  7 "
           "ASF及双向";
  if (n.contains("_los_reference"))
    return "1 参考像元";
  if (n.contains("_reason"))
    return "1 无效  2 水体  3 未知  4 未过阈值  5 排除  6 保留";
  if (n.contains("_reliability"))
    return "1 排除  2 相干性 <0.4  3 [0.4,0.6)  4 [0.6,0.8)  5 ≥0.8";
  if (n.contains("_conncomp") || n.contains("_components"))
    return "0 无域，正整数为独立连通域编号";
  if (n.contains("_mask") || n.contains("_validity"))
    return "0 无效  1 有效";
  return {};
}
inline QColor color(int k) {
  static const QColor colors[] = {"#778899", "#275da7", "#dd6b35", "#d2a039",
                                  "#9354bc", "#15997d", "#4b7638"};
  return colors[unsigned(k) % 7];
}

struct Presentation {
  platform7::SarProduct product;
  platform7::SarBand band;
  Style style = Style::None;
  QString legend;
  QJsonObject report;
  QString reportError;
  QPair<double, double> range;
  bool known() const { return !band.file.isEmpty(); }
  QJsonObject preset() const {
    auto b = band.nativeFields;
    if (style == Style::Components)
      return b["classes"].isArray() ? b : QJsonObject{};
    if (style == Style::Los && report["limitMm"].toDouble() > 0) {
      b["p02"] = range.first;
      b["p98"] = range.second;
    }
    return b["p02"].isDouble() && b["p98"].isDouble() ? b : QJsonObject{};
  }
};

inline QString categoryLegend(const QString &role, const QString &type,
                              const QString &file) {
  if (role == "mask")
    return legend("_mask");
  if (role == "reliability")
    return legend("_reliability");
  if (role == "components")
    return legend("_components");
  if (role == "reference")
    return legend("_los_reference");
  if (role == "cyclecandidates")
    return legend("_los_cycle_candidates");
  if (role == "interpolationreason")
    return legend("_interp_reason");
  if (role == "domainstatus")
    return legend("domain_status.tif");
  if (role == "risk" && type == "ALOS1_IFG")
    return legend("slope_risk.tif");
  if (role == "reason") {
    if (type == "LOSDisplacement")
      return legend("_los_reason");
    if (type == "ALOS1_IFG")
      return legend("alos_reason.tif");
    if (file.contains("_interp_reason"))
      return legend(file);
    return legend("_reason");
  }
  return role.isEmpty() ? legend(file) : QString();
}

// Only standalone files or entries lacking semantic information reach here.
inline Style legacyStyle(const QFileInfo &info, const QString &sensor) {
  const QString n = info.fileName();
  if (sensor == "ALOS1" || info.dir().exists("alos.qsar")) {
    if (n == "unw_phase.tif")
      return Style::Unwrapped;
    if (n.endsWith("_phase.tif") || n == "wrapped_phase_rad.tif" ||
        n == "filtered_phase.tif")
      return Style::Wrapped;

    if (n == "conncomp.tif")
      return Style::Components;
    if (n == "coherence.tif" || n == "coherence_raw.tif")
      return Style::Coherence;
  }
  if (n.startsWith("S1_", Qt::CaseInsensitive) &&
      n.endsWith("_unw_phase.tif", Qt::CaseInsensitive))
    return Style::Unwrapped;
  if (n.startsWith("NISAR_")) {
    if (n.endsWith("_ifg_filtered_phase.tif"))
      return Style::Wrapped;
    if (n.endsWith("_coh.tif"))
      return Style::Coherence;
    if (n.endsWith("_conncomp.tif"))
      return Style::Components;
    if (n.endsWith("_unw_phase.tif"))
      return Style::Unwrapped;
  }
  Style style = Style::None;
  if (n == "wrapped_phase_rad.tif" || n == "wrappedPhase.tif")
    style = Style::Wrapped;
  else if (n == "coherence.tif")
    style = Style::Coherence;
  else if (n == "connected_components.tif")
    style = Style::Components;
  else if (n == "los_mm.tif")
    style = Style::Los;
  else if (n == "unwrapped_phase_rad.tif")
    style = Style::Unwrapped;
  if (style == Style::None)
    return style;

  if (sensor == "NISAR")
    return style;
  const auto report =
      readReport(info.absoluteFilePath(), info.dir().filePath("report.json"))
          .data;
  const auto product = report["product"].toString();
  if (report["source"].toObject()["root"].toString().startsWith(
          "/science/LSAR/") ||
      product == "RIFG" || product == "RUNW" || product == "RSLC")
    return style;
  return Style::None;
}

// A single manifest and report can serve every layer opened in one batch.
inline Presentation forBand(const platform7::SarProduct &product,
                            const QString &path, const Report &quality = {}) {
  Presentation out;
  const QFileInfo file(path);
  out.band = platform7::bandForFile(product, path);
  if (out.known()) {
    out.product = product;
    out.report = quality.data;
    out.reportError = quality.error;
  }
  const auto &role = out.band.role;
  out.style = fromRole(role, out.band.unit);
  if (role.isEmpty() || role == "phase")
    out.style = legacyStyle(file, out.product.sensor);
  out.legend = categoryLegend(role, out.product.type, file.fileName());
  out.range = limits(out.band.nativeFields);
  if (out.style == Style::Coherence)
    out.range = {0., 1.};
  if (out.style == Style::Wrapped)
    out.range = {-3.141592653589793, 3.141592653589793};
  if (out.style == Style::Los) {
    double bound = out.report["limitMm"].toDouble();
    if (!(bound > 0))
      bound = limit(out.band.nativeFields);
    out.range = {-bound, bound};
  }
  return out;
}

inline Presentation presentation(QString path, QString manifest = {}) {
  const QFileInfo info(path);
  auto p = manifest.endsWith(".qsar", Qt::CaseInsensitive)
               ? platform7::readProduct(manifest)
               : platform7::productForBand(path);
  // Older ALOS geocodes store their product inside the report, with no
  // separate manifest. Require an exact file reference before using it.
  if (!p.error.isEmpty() && info.fileName().startsWith("ALOS1_") &&
      info.fileName().endsWith("_unwrapped_rad.tif")) {
    const auto source = info.dir().filePath("report.json");
    auto qa = readReport(path, source);
    auto root = qa.data["product"].toObject();
    if (root["productType"] == "ALOS1_GEO" &&
        platform7::productDetail::resolve(info.dir(),
                                          qa.data["file"].toString()) ==
            info.absoluteFilePath()) {
      root["bands"] = QJsonArray{QJsonObject{{"file", info.fileName()},
                                             {"layerType", "phase"},
                                             {"unit", qa.data["unit"]}}};
      root["report"] = "report.json";
      return forBand(platform7::describeProduct(source, root, {}), path, qa);
    }
  }
  return forBand(p, path, readReport(p.manifest, p.report));
}

inline void appendMetadata(QTreeWidget *tree, const Presentation &d,
                           QTreeWidgetItem *parent = nullptr) {
  if (!tree || !d.known())
    return;
  const QStringList heading{"波段与质量"};
  auto section = parent ? new QTreeWidgetItem(parent, heading)
                        : new QTreeWidgetItem(tree, heading);
  section->setFirstColumnSpanned(true);
  section->setExpanded(!parent);
  for (const auto &field :
       diagnostics(d.product, {d.report, d.reportError}, d.band)) {
    auto row =
        new QTreeWidgetItem(section, QStringList{field.first, field.second});
    row->setToolTip(0, field.first);
    row->setToolTip(1, field.second);
  }
}
} // namespace bandStyle
