#pragma once
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRect>
#include <QThread>
#include <QVector>
#include <atomic>
#include <functional>
#include <stdexcept>

namespace pipeline7 {
inline void check(bool ok, QString why) {
  if (!ok)
    throw std::runtime_error(why.toUtf8().constData());
}
struct Spec {
  QString title;
  QStringList options;
  bool pair = false;
};
inline const QMap<QString, Spec> &registry() {
  static const QMap<QString, Spec> list{
      {"S1/register", {"配准", {"dem"}, true}},
      {"S1/ifg", {"干涉", {"range", "azimuth"}, true}},
      {"S1/diff_ifg", {"差分干涉", {"range", "azimuth", "dem"}, true}},
      {"S1/filter", {"滤波", {"alpha", "window", "threshold"}}},
      {"S1/unwrap", {"雷达解缠", {"looks", "threshold", "minArea"}}},
      {"S1/geocode", {"解缠相位地理编码", {"interpolate"}}},
      {"S1/los", {"LOS 位移", {"roi", "grade"}}},
      {"NISAR/import",
       {"导入 RIFG / RUNW / GUNW", {"frequency", "threshold", "sign"}}},
      {"NISAR/filter",
       {"RIFG 滤波", {"roi", "amplitude", "alpha", "window", "threshold"}}},
      {"NISAR/unwrap", {"雷达解缠", {"looks", "threshold", "minArea"}}},
      {"ALOS1/import", {"导入 CEOS", {}}},
      {"ALOS1/register_ifg",
       {"配准与干涉", {"range", "azimuth", "roi", "height", "radius"}, true}},
      {"ALOS1/diff_ifg", {"常高干涉图转差分干涉图", {"dem", "geoid"}}},
      {"ALOS1/filter",
       {"滤波",
        {"alpha", "window", "threshold", "grid", "adaptive", "power", "slope",
         "multi"}}},
      {"ALOS1/unwrap",
       {"解缠",
        {"threshold", "looks", "minArea", "tile", "halo", "workers",
         "autoLooks", "cost", "maxRegions"}}},
      {"ALOS1/geocode", {"椭球高 DEM 地理编码", {"dem"}}}};
  return list;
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
    check(QStringList{"HH", "HV", "VV", "VH"}.contains(pol), "请选择有效极化");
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
      else if (QStringList{"interpolate", "amplitude", "adaptive", "power",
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
    if (key == "S1/los" || key == "NISAR/filter")
      check(options.contains("roi"), "必须指定 roi [列,行,宽,高]，从零开始");
    if (key == "NISAR/import")
      check(options.contains("frequency"), "请确认频组 A 或 B");
  }
};
struct Control {
  std::atomic_bool stop{false}, paused{false};
};
using Progress = std::function<void(int, QString)>;
using Dispatch = std::function<QString(const Request &, Control &, Progress)>;
using Notify = std::function<void(int, QJsonObject)>;
// A concrete input starts a new chain. Dependencies never cross a failed step.
inline QJsonArray run(QVector<Request> jobs, Control &ctl, Dispatch dispatch,
                      Notify notify) {
  check(!jobs.isEmpty(), "任务为空");
  for (int i = 0; i < jobs.size(); i++)
    jobs[i].validate(i > 0);
  QString last;
  QJsonArray results;
  for (int i = 0; i < jobs.size(); i++) {
    while (ctl.paused && !ctl.stop)
      QThread::msleep(80);
    auto j = jobs[i];
    auto event = j.json();
    QElapsedTimer elapsed;
    elapsed.start();
    bool linked = j.input == "$prev" || j.secondary == "$prev";
    if (ctl.stop)
      event["state"] = "已取消";
    else if (linked && last.isEmpty())
      event["state"] = "依赖失败";
    else {
      if (j.input == "$prev")
        j.input = last;
      if (j.secondary == "$prev")
        j.secondary = last;
      event = j.json();
      try {
        auto tick = [&](int pct, QString msg) {
          notify(i, {{"state", "运行中"}, {"percent", pct}, {"message", msg}});
        };
        tick(0, j.key);
        QString path = dispatch(j, ctl, tick);
        check(!path.isEmpty() && QFileInfo(path).isFile(), "未返回成果文件");
        event["path"] = path;
        event["state"] = "完成";
      } catch (const std::exception &e) {
        event["state"] = ctl.stop ? "已取消" : "失败";
        event["error"] = QString::fromUtf8(e.what());
      } catch (...) {
        event["state"] = "失败";
        event["error"] = "未知异常";
      }
    }
    event["elapsedMs"] = double(elapsed.elapsed());
    last = event.value("path").toString();
    results.append(event);
    notify(i, event);
  }
  return results;
}
QString execute(const Request &, Control &, Progress);
} // namespace pipeline7
