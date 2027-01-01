#pragma once
#include "domain/Stage.h"
#include <QFileInfo>
#include <QTreeWidget>
#include <algorithm>
#include <cmath>

namespace nisarView {
inline QJsonObject meta(const QJsonObject &root) {
  if(root["nisar"].isObject())return root["nisar"].toObject();
  return root["metadata"].toObject()["nisar"].toObject();
}
inline QJsonObject band(const QJsonObject &root, QString path) {
  for (auto v : root["bands"].toArray())
    if (v.toObject()["file"].toString() == QFileInfo(path).fileName())
      return v.toObject();
  return {};
}
inline QString group(const QJsonObject &root) {
  auto m = meta(root);
  auto date = [&](QString k) { return m[k].toString().left(10); };
  auto a = date("referenceZeroDopplerStartTime"),
       b = date("secondaryZeroDopplerStartTime");
  QString label=root["productType"].toString().mid(6);
  if(root["nisar"].isObject()) label=root["productType"]=="FilteredPhase"?"RIFG 滤波":"雷达解缠";
  return "NISAR " + label +
         (a.isEmpty() || b.isEmpty() ? QString() : " · " + a + " / " + b);
}
inline QString title(QJsonObject b) {
  auto key = b["name"].toString();
  if(key.isEmpty()){
    auto file=b["file"].toString();
    QString label=file.endsWith("_coh.tif")?"相干性":file.endsWith("_conncomp.tif")?"连通域":
      file.endsWith("_ifg_filtered_phase.tif")?"滤波相位 (rad)":file.endsWith("_raw_unw_phase.tif")?"原始解缠 (rad)":
      file.endsWith("_unw_phase.tif")?"解缠相位 (rad)":file.endsWith("_mask.tif")?"掩膜":
      file.endsWith("_reliability.tif")?"可靠等级":file.endsWith("_reason.tif")?"排除原因":
      file.endsWith("_residue.tif")?"残差点":"回缠误差 (rad)";
    return b["polarization"].toString()+" "+label;
  }
  return b["polarization"].toString() + " " +
         (key == "los_mm"                 ? "LOS 位移 (mm)"
          : key == "coherence"            ? "相干性"
          : key == "connected_components" ? "解缠连通域"
          : key == "wrapped_phase_rad"    ? "缠绕相位 (rad)"
                                          : "解缠相位 (rad)");
}
inline double limit(QJsonObject b) {
  double v =
      std::max(std::abs(b["p02"].toDouble()), std::abs(b["p98"].toDouble()));
  return v > 0 ? v : 1.;
}
enum class NisarStyle { None, Wrapped, Coherence, Components, Los, Unwrapped };
inline QColor classColor(double id) {
  return QColor::fromHsv(int(std::fmod(id * 137.507764, 360.)), 180, 214);
}
inline QPair<double, double> limits(const QJsonObject &b) {
  if (b["name"] == "coherence")
    return {0., 1.};
  if (b["name"] == "los_mm")
    return {-limit(b), limit(b)};
  double lo = b["p02"].toDouble(-1), hi = b["p98"].toDouble(1);
  if (hi <= lo) {
    lo -= 1;
    hi += 1;
  }
  return {lo, hi};
}
inline QRgb nisarPixel(NisarStyle style, double v, double lo, double hi) {
  if (!std::isfinite(v))
    return 0;
  if (style == NisarStyle::Wrapped) {
    constexpr double pi = 3.141592653589793;
    return QColor::fromHsv(
               (qRound(std::remainder(v, 2 * pi) * 180 / pi) + 180) % 360, 225,
               235)
        .rgb();
  }
  if (style == NisarStyle::Components) {
    if (v <= 0 || std::floor(v) != v)
      return 0;
    return classColor(v).rgb();
  }
  auto mix = [](QRgb a, QRgb b, double t) {
    auto channel = [t](int x, int y) { return qRound(x + (y - x) * t); };
    return qRgb(channel(qRed(a), qRed(b)), channel(qGreen(a), qGreen(b)),
                channel(qBlue(a), qBlue(b)));
  };
  if (style == NisarStyle::Los) {
    const double limit = std::max(std::abs(lo), std::abs(hi));
    return mix(qRgb(255, 255, 255),
               v < 0 ? qRgb(33, 102, 172) : qRgb(178, 24, 43),
               limit > 0 ? std::min(1., std::abs(v) / limit) : 0.);
  }
  const double t = style == NisarStyle::Coherence ? std::clamp(v, 0., 1.)
                   : hi > lo ? std::clamp((v - lo) / (hi - lo), 0., 1.)
                             : .5;
  const QRgb ramp[] = {qRgb(68, 1, 84), qRgb(59, 82, 139), qRgb(33, 145, 140),
                       qRgb(94, 201, 98), qRgb(253, 231, 37)};
  const int i = std::min(3, int(t * 4));
  return mix(ramp[i], ramp[i + 1], t * 4 - i);
}
inline bool show(QTreeWidget *tree, QString path, double &scale) {
  QFileInfo f(path);
  QJsonObject root;
  for(QString file:{"nisar.qsar","filtered.qsar","unwrapped.qsar"}){
    if(!f.dir().exists(file))continue;
    auto q=stage::read(f.dir().filePath(file));
    if((q["nisar"].isObject()||q["productType"].toString().startsWith("NISAR_"))&&!band(q,path).isEmpty()){root=q;break;}
  }
  if(root.isEmpty())return false;
  auto b=band(root,path),m=meta(root);
  tree->clear();
  auto parent = new QTreeWidgetItem(tree, QStringList{group(root)});
  parent->setFirstColumnSpanned(true);
  parent->setExpanded(true);
  auto row = [&](QString key, QString value) {
    if (value.isEmpty())
      return;
    auto item = new QTreeWidgetItem(parent, QStringList{key, value});
    item->setToolTip(0, key);
    item->setToolTip(1, value);
  };
  auto section = [&](QString name) {
    parent = new QTreeWidgetItem(tree, QStringList{name});
    parent->setFirstColumnSpanned(true);
    parent->setExpanded(true);
  };
  auto field = [&](QString label, QJsonValue value) {
    if (value.isNull() || value.isUndefined())
      return;
    if (value.isArray() || value.isObject()) {
      auto doc = value.isArray() ? QJsonDocument(value.toArray())
                                 : QJsonDocument(value.toObject());
      row(label,
          QString::fromUtf8(doc.toJson(QJsonDocument::Compact)).left(1024));
    } else if (value.isDouble())
      row(label, QString::number(value.toDouble(), 'g', 11));
    else if (value.isBool())
      row(label, value.toBool() ? "是" : "否");
    else
      row(label, value.toString());
  };
  row("波段", title(b));
  row("清单版本", root["softwareVersion"].toString());
  row("质量报告", f.dir().filePath(root["report"].toString("report.json")));
  row("产品文件", root["sourceMaster"].toString());
  row("坐标空间", root["radar"].toBool() ? "雷达行列" : "地图");
  row("影像尺寸",
      QString("%1 × %2").arg(b["width"].toInt()).arg(b["height"].toInt()));
  row("文件", f.absoluteFilePath());
  if(root["nisar"].isObject()){
    auto report=stage::read(f.dir().filePath(root["productType"]=="FilteredPhase"?"filtered_quality.json":"unwrap_quality.json"));
    field("原雷达选区",m["radarWindow"]);field("滤波输入",m["input"]);
    field("独立视数诊断",m["looksDiagnostic"]);
    field("雷达物理轴可用",m["radarGrid"].toObject()["available"]);
    auto qa=report["filterQuality"].toObject();
    field("残差点减少 (%)",qa["residueReductionPercent"]);field("新疆回归",qa["xj_regression"]);
    field("解缠分块数",report["tileCount"]);field("跳过分块",report["skippedTiles"]);
    field("连通域数",report["regions"]);field("整周冲突",report["cycleConflicts"]);
    field("弱匹配",report["weakPairs"]);field("接缝",report["seamDiagnostics"]);
    field("回缠 RMS (rad)",report["rewrapRmseRad"]);
    m.remove("valid_pixels");m.remove("quality");m.remove("xj_regression");
  }
  for (auto pair :
       QStringList{"频率组|frequency", "极化|polarization", "轨道|trackNumber",
                   "帧|frameNumber", "方向|orbitPassDirection",
                   "主影像|referenceZeroDopplerStartTime",
                   "辅影像|secondaryZeroDopplerStartTime",
                   "相干阈值|coherence_threshold", "相位有效像元|valid_pixels",
                   "波长 (m)|wavelength_m", "转换符号|sign",
                   "参考像元数|reference_pixels", "参考值 (mm)|reference_mm",
                   "参考连通域|reference_component"})
    row(pair.section('|', 0, 0),
        m[pair.section('|', 1)].toVariant().toString());
  if (m.contains("valid_pixels") && b["width"].toInt() > 0 &&
      b["height"].toInt() > 0)
    row("整幅相位有效率",
        QString::number(100. * m["valid_pixels"].toDouble() /
                            b["width"].toInt() / b["height"].toInt(),
                        'f', 2) +
            "%");
  field("色限抽样数", b["display_sample_count"]);
  if (b["p02"].isDouble() && b["p98"].isDouble() &&
      b["name"] != "connected_components")
    row("抽样 P2 / P98",
        QString("%1 / %2").arg(b["p02"].toDouble()).arg(b["p98"].toDouble()));
  if (b["name"] == "los_mm") {
    const auto mode = m["reference_mode"].toString();
    row("参考基准", mode == "auto"    ? "自动参考区"
                    : mode == "cc"    ? "指定连通域"
                    : mode == "all"   ? "全场"
                    : mode == "union" ? "多区并集"
                    : mode == "point" ? "单点"
                    : mode == "rectangle" || m.contains("reference_roi")
                        ? "参考区中位数"
                        : "输入产品基准，未重新归零");
    field("LOS 有效像元", m["los_valid_pixels"]);
    field("中位数样本数", m["reference_median_samples"]);
    field("参考区（从 0 开始）", m.contains("reference_rois")
                                     ? m["reference_rois"]
                                     : m["reference_roi"]);
    row("方向约定", "朝向卫星为正，需核实相位符号");
    scale = limit(b);
    row("蓝白红色限", QString("±%1 mm").arg(scale));
  }
  if (b["name"] == "coherence")
    row("色限", "0 至 1");
  if (b["name"] == "connected_components")
    row("分类",
        QString("0 无效，%1 个连通域").arg(b["classes"].toArray().size()));
  if (b["name"] == "wrapped_phase_rad")
    row("色限", "−π 至 π，循环色带");
  const auto quality = m["quality"].toObject(),
             physics = m["physics"].toObject(),
             diag = m["diagnostics"].toObject();
  if (!quality.isEmpty()) {
    section("有效覆盖及边界检查");
    field("覆盖像元", quality["coverage_pixels"]);
    field("相位有效像元", quality["phase_valid_pixels"]);
    if (quality["valid_in_coverage_pct"].isDouble())
      row("覆盖内有效率",
          QString::number(quality["valid_in_coverage_pct"].toDouble(), 'f', 2) +
              "%");
    row("覆盖依据", quality["coverage_basis"] == "coherence_proxy"
                        ? "相干性估算"
                        : "产品掩膜或距离范围");
    field("低相干像元", quality["low_coherence_in_coverage"]);
    field("无效子条带像元", quality["invalid_subswath_pixels"]);
    field("距离越界像元", quality["outside_ranges_pixels"]);
    const auto edge = quality["right_edge"].toObject();
    if (edge["applicable"].toBool()) {
      field("疑似右缘异常", edge["suspect"]);
      field("水平条纹", edge["horizontal_streaks"]);
      field("覆盖下降", edge["coverage_drop"]);
      field("检查列数", edge["span_columns"]);
    }
    field("产品掩膜", quality["mask_path"]);
    field("有效掩膜", quality["valid_mask_path"]);
  }
  if (!physics.isEmpty()) {
    section("频率、方向及校正信息");
    field("中心频率 (Hz)", physics["center_frequency_hz"]);
    field("转换 (mm/rad)", physics["mm_per_rad"]);
    field("整周 (mm)", physics["cycle_mm"]);
    field("符号核查", physics["sign_status"]);
    field("导出时应用校正", physics["corrections_applied_by_export"]);
    const auto corrections = physics["corrections"].toArray();
    row("校正信息条目", QString::number(corrections.size()));
    for (int i = 0; i < qMin(8, corrections.size()); ++i)
      field(QString("校正信息 %1").arg(i + 1), corrections.at(i));
  }
  if (!diag.isEmpty()) {
    section("连通域与残差诊断");
    field("连通域数", diag["component_count"]);
    field("疑似整周跳变边数", diag["jump_edge_count"]);
    field("推荐参考区", diag["recommended_roi"]);
    field("推荐区相干性", diag["recommended_coherence"]);
    field("推荐区 σ (rad)", diag["recommended_sigma_rad"]);
    const auto plane = diag["plane"].toObject(),
               height = diag["height"].toObject();
    field("斜坡拟合可用", plane["available"]);
    field("列斜率 (mm/列)", plane["mm_per_col"]);
    field("行斜率 (mm/行)", plane["mm_per_row"]);
    field("残差 RMS (mm)", plane["residual_rms_mm"]);
    field("高程拟合可用", height["available"]);
    field("高程相关系数", height["pearson"]);
    field("高程斜率 (mm/m)", height["mm_per_m"]);
    field("跳变样例", diag["jump_examples"]);
  }
  if (m["xj_regression"].isObject()) {
    section("新疆基准回归");
    const auto regression = m["xj_regression"].toObject();
    for (auto i = regression.begin(); i != regression.end(); ++i)
      field(i.key(), i.value());
  }
  return true;
}
} // namespace nisarView
