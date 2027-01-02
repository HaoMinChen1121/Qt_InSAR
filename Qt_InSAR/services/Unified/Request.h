#pragma once
#include "domain/Polarization.h"
#include "sensors/Sentinel1/SentinelAdapter.h"
#include "sensors/NISAR/NisarAdapter.h"
#include "sensors/ALOS/AlosAdapter.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <stdexcept>

namespace pipeline7 {
inline void check(bool ok, QString why) {
  if (!ok)
    throw std::runtime_error(why.toUtf8().constData());
}
// One list for the UI, plan validator and executable routing table.
// Enumerating metadata does not require linking any numerical services.
template <class Visitor> void visitAdapters(Visitor visit) {
  visit(SentinelAdapter{});
  visit(NisarAdapter{});
  visit(AlosAdapter{});
}
inline const Operations &registry() {
  static const Operations list = [] {
    Operations result;
    visitAdapters([&](auto adapter) {
      const auto steps = adapter.operations();
      for (auto it = steps.cbegin(); it != steps.cend(); ++it)
        result.insert(adapter.sensor() + "/" + it.key(), it.value());
    });
    return result;
  }();
  return list;
}
inline const QStringList &channelsFor(const QString &key) {
  // RIFG filtering and native unwrap retain their existing linear-only contract.
  return key == "NISAR/import" || key == "NISAR/los"
      ? platform7::nisarProductChannels() : platform7::linearChannels();
}
struct Request {
  QString key, input, secondary, output, pol;
  QJsonObject options;
  QString sensor() const { return key.section('/', 0, 0); }
  QString step() const { return key.section('/', 1, 1); }
  QRect roi() const {
    auto a = options["roi"].toArray();
    return a.size() == 4
               ? QRect(a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt())
               : QRect();
  }
  QJsonObject json() const {
    return {{"key", key},       {"input", input}, {"secondary", secondary},
            {"output", output}, {"pol", pol},     {"options", options}};
  }
  static Request parse(QJsonObject a) {
    for (auto k : a.keys())
      check(QStringList{"key", "input", "secondary", "output", "pol", "options"}
                    .contains(k) &&
                (k == "options" ? a[k].isObject() : a[k].isString()),
            "无效任务字段 " + k);
    return {a["key"].toString(),       a["input"].toString(),
            a["secondary"].toString(), a["output"].toString(),
            a["pol"].toString(),       a["options"].toObject()};
  }
  void validate(bool previous) const {
    check(registry().contains(key), "未知操作 " + key);
    auto spec = registry().value(key);
    check(QDir::isAbsolutePath(input) || (previous && input == "$prev"),
          "需要绝对输入路径，首步不能引用上一步");
    check(spec.pair ? (QDir::isAbsolutePath(secondary) ||
                       (previous && secondary == "$prev"))
                    : secondary.isEmpty(),
          "请检查辅景输入");
    check(key == "S1/geocode" ? output.isEmpty() : QDir::isAbsolutePath(output),
          "请指定绝对输出目录，S1 地理编码沿用原目录并留空");
    check(channelsFor(key).contains(pol), "请选择有效极化");
    for (auto k : options.keys()) {
      auto v = options[k];
      check(spec.options.contains(k), "不支持的参数 " + k);
      bool valid = false;
      if (k == "dem" || k == "geoid")
        valid = QDir::isAbsolutePath(v.toString());
      else if (k == "roi") {
        auto a = v.toArray();
        valid = a.size() == 4;
        for (int i = 0; i < a.size(); i++)
          valid &= a.at(i).toInt(-1) >= (i >= 2 ? 1 : 0) &&
                   a.at(i).toInt() < 100000000;
      } else if (k == "frequency")
        valid = v == "A" || v == "B";
      else if (k == "alpha" || k == "threshold")
        valid = v.toDouble(-1) >= 0 && v.toDouble() <= 1;
      else if (k == "looks")
        valid = v.toDouble() >= 1 && v.toDouble() <= 1000;
      else if (QStringList{"qualityBands", "mcf", "diagnostics", "interpolate", "amplitude", "adaptive", "power",
                           "slope", "multi", "autoLooks"}
                   .contains(k))
        valid = v.isBool();
      else if (k == "radius")
        valid = QList<int>{48, 96, 192, 384}.contains(v.toInt());
      else if (k == "height")
        valid = v.toDouble(-501) >= -500 && v.toDouble() <= 9000;
      else if (k == "window")
        valid = QList<int>{8, 16, 32, 64, 128}.contains(v.toInt());
      else if (k == "sign")
        valid = v.toInt() == 1 || v.toInt() == -1;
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
            {"grade", {2, 5}}};
        auto r = ranges.value(k);
        valid = ranges.contains(k) && v.toInt(-1) >= r.first &&
                v.toInt(-1) <= r.second;
      }
      check(valid, "参数错误 " + k);
    }
    if (options.contains("tile"))
      check(options["halo"].toInt(128) <= options["tile"].toInt() / 4,
            "单侧重叠不能超过分块边长的四分之一");
    if (step() == "diff_ifg" || key == "ALOS1/geocode")
      check(options.contains("dem"), "必须指定 DEM");
    if (step() == "los" || key == "NISAR/filter")
      check(options.contains("roi"), "必须指定 roi [列,行,宽,高]，从零开始");
    if (key == "NISAR/los")
      check(options.contains("sign"), "必须确认相位符号");
    if (key == "NISAR/import" || key == "NISAR/los")
      check(options.contains("frequency"), "请确认频组 A 或 B");
  }
};
} // namespace pipeline7
