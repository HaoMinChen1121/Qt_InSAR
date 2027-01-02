#pragma once
#include "domain/params/RegionOptions.h"
#include <QDir>
#include <QMap>
#include <QStringList>

namespace parameters {
inline bool fileOption(const QString &k) {
  return QStringList{"dem","geoid","mask","gridReference","coherenceFile",
                     "delayFile","asfPhase","asfLos"}.contains(k);
}

inline bool validOption(const QString &k, QJsonValue v, const QString &key) {
  bool valid = false;
  if (fileOption(k))
    valid = QDir::isAbsolutePath(v.toString());
  else if (k == "roi" || k == "looksRoi")
    valid = region(v).isValid();
  else if (k == "seed") {
    auto a = v.toArray();
    valid = a.size() == 2;
    for (auto n : a)
      valid &= n.toInt(-100000000) > -100000000 && n.toInt() < 100000000;
  } else if (k == "areas") {
    auto boxes = v.toArray();
    valid = !boxes.isEmpty() && boxes.size() <= 4096;
    for (auto box : boxes) valid &= region(box).isValid();
  } else if (k == "reference") {
    valid = v.isString() && !v.toString().trimmed().isEmpty();
    if (valid) { const NisarReference parsed(v.toString()); Q_UNUSED(parsed); }
  } else if (k == "gridMode")
    valid = QStringList{"auto","local","epsg","asf","dem"}.contains(v.toString());
  else if (k == "swaths") {
    auto values = v.toArray();
    QStringList available{"IW1","IW2","IW3"};
    valid = !values.isEmpty();
    for (auto swath : values) valid &= available.removeOne(swath.toString());
  } else if (k == "prefix") {
    auto prefix = v.toString();
    valid = !prefix.trimmed().isEmpty() && prefix != "." && prefix != ".." &&
            !prefix.endsWith('.') && !prefix.endsWith(' ');
    for (auto ch : prefix)
      valid &= ch.unicode() >= 32 && !QStringLiteral("/\\:*?\"<>|").contains(ch);
  } else if (k == "limit")
    valid = v.toDouble(-1) >= 0 && v.toDouble() <= 100000;
  else if (k == "frequency")
    valid = v == "A" || v == "B";
  else if (k == "concentration" || k == "alpha" || k == "threshold")
    valid = v.toDouble(-1) >= 0 && v.toDouble() <= 1;
  else if (k == "looks")
    valid = v.toDouble() >= 1 && v.toDouble() <= (key.startsWith("ALOS1/") ? 1000 : 10000);
  else if (QStringList{"center","flatEarth","phaseAlign","azimuthRamp","prefilter","visualization",
                       "legacyPerIw","saveComplex","snaphu","qualityBands", "mcf", "diagnostics", "interpolate", "amplitude", "adaptive", "power",
                       "slope", "multi", "autoLooks"}
               .contains(k))
    valid = v.isBool();
  else if (k == "radius")
    valid = QList<int>{48, 96, 192, 384}.contains(v.toInt());
  else if (k == "height")
    valid = v.toDouble(-501) >= -500 && v.toDouble() <= 9000;
  else if (k == "window")
    valid = QList<int>{8, 16, 32, 64, 128}.contains(v.toInt()) ||
            (!key.startsWith("ALOS1/") && v.toInt() == 256);
  else if (k == "sign")
    valid = v.toInt() == 1 || v.toInt() == -1;
  else if (k == "minArea" && !key.startsWith("ALOS1/"))
    valid = v.toInt() >= 1 && v.toInt() <= 100000000;
  else {
    static const QMap<QString, QPair<int, int>> ranges{
        {"maxRegions", {256, 16384}},
        {"range", {1, 32}},
        {"azimuth", {1, 32}},
        {"tile", {64, 4096}},
        {"halo", {4, 1024}},
        {"workers", {1, 16}},
        {"grid", {0, 3}},
        {"cost", {200, 400}},
        {"minArea", {50, 10000}},
        {"referenceMode", {0,3}}, {"epsg", {1,999999}}, {"grade", {2, 5}}};
    auto r = ranges.value(k);
    valid = ranges.contains(k) && v.toInt(-1) >= r.first &&
            v.toInt(-1) <= r.second;
  }
  return valid;
}

inline void validateCombination(const QString &key, const QJsonObject &v) {
  auto require = [](bool ok, const QString &reason) {
    if (!ok) throw std::runtime_error(reason.toStdString());
  };
  if (key == "S1/ifg" || key == "S1/diff_ifg") {
    const auto mode = v["gridMode"].toString("auto");
    require(mode != "epsg" || v.contains("epsg"), "手动格网需要 EPSG 代码");
    require(mode != "dem" || v.contains("dem"), "继承 DEM 格网需要 DEM");
    require(mode != "asf" || v.contains("gridReference"), "继承 ASF 格网需要参考栅格");
    require(key != "S1/diff_ifg" || v["flatEarth"].toBool(true), "差分干涉必须启用去平地");
  } else if (key == "ALOS1/register_ifg") {
    require(!v.contains("seed") || !v.contains("dem"), "手动配准不支持 DEM");
    require(!v.contains("geoid") || v.contains("dem"), "指定大地水准面时需选择 DEM");
    require(!v["center"].toBool() || !v.contains("roi"), "中心窗口与指定选区互斥");
    auto r = region(v["roi"]);
    require(!v.contains("roi") || (r.width() >= 128 && r.height() >= 128), "选区边长至少 128");
  } else if (key == "NISAR/filter") {
    require(!v.contains("looksRoi") || region(v["roi"]).contains(region(v["looksRoi"])),
            "估计区须在滤波范围内");
  } else if (key == "NISAR/los") {
    require(v.contains("roi") != v.contains("reference"), "请指定 roi 或 reference，二选一");
  } else if (key.endsWith("/los")) {
    int mode = v["referenceMode"].toInt();
    require(mode != 0 || v.contains("roi"), "手动基准需要选区");
    require((mode == 2) == v.contains("areas"), "多矩形模式需要 areas，其他模式请清空");
    require(mode == 0 || !v.contains("roi"), "非手动模式请清空单个选区");
    require(mode != 3 || v.contains("coherenceFile"), "自动基准需要相干性栅格");
    require(v.contains("asfPhase") == v.contains("asfLos"), "请同时提供 ASF 解缠相位和 LOS");
  }
}
} // namespace parameters
