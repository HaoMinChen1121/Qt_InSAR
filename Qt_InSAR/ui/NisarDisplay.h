#pragma once
#include "domain/Stage.h"
#include <QFileInfo>
#include <QTreeWidget>
#include <algorithm>
#include <cmath>

namespace nisarView {
inline QJsonObject meta(const QJsonObject &root) {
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
  return "NISAR " + root["productType"].toString().mid(6) +
         (a.isEmpty() || b.isEmpty() ? QString() : " · " + a + " / " + b);
}
inline QString title(QJsonObject b) {
  auto key = b["name"].toString();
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
inline bool show(QTreeWidget *tree, QString path, double &scale) {
  QFileInfo f(path);
  if (!f.dir().exists("nisar.qsar"))
    return false;
  auto root = stage::read(f.dir().filePath("nisar.qsar"));
  auto b = band(root, path), m = meta(root);
  if (b.isEmpty() || !root["productType"].toString().startsWith("NISAR_"))
    return false;
  tree->clear();
  auto parent = new QTreeWidgetItem(tree, QStringList{group(root)});
  parent->setFirstColumnSpanned(true);
  parent->setExpanded(true);
  auto row = [&](QString key, QString value) {
    if (value.isEmpty())
      return;
    auto item = new QTreeWidgetItem(parent, QStringList{key, value});
    item->setToolTip(1, value);
  };
  row("波段", title(b));
  row("产品文件", root["sourceMaster"].toString());
  row("坐标空间", root["radar"].toBool() ? "雷达行列" : "地图");
  row("影像尺寸",
      QString("%1 × %2").arg(b["width"].toInt()).arg(b["height"].toInt()));
  row("文件", f.absoluteFilePath());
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
    row("相位有效率",
        QString::number(100. * m["valid_pixels"].toDouble() /
                            b["width"].toInt() / b["height"].toInt(),
                        'f', 2) +
            "%");
  if (b.contains("p02"))
    row("抽样 P2 / P98",
        QString("%1 / %2").arg(b["p02"].toDouble()).arg(b["p98"].toDouble()));
  if (b["name"] == "los_mm") {
    row("参考基准", m.contains("reference_roi") ? "参考区中位数"
                                                : "输入产品基准，未重新归零");
    row("方向约定", "朝向卫星为正，需核实相位符号");
    if (!root["radar"].toBool()) {
      scale = limit(b);
      row("蓝白红色限", QString("±%1 mm").arg(scale));
    }
  }
  if (b["name"] == "coherence")
    row("色限", "0 至 1");
  if (b["name"] == "connected_components")
    row("分类", "0 无效，正整数为连通域编号");
  if (b["name"] == "wrapped_phase_rad")
    row("色限", "−π 至 π，循环色带");
  return true;
}
} // namespace nisarView
