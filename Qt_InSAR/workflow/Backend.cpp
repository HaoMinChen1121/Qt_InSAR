#include "Plan.h"
#include "algorithms/AlosFlow.h"
#include "algorithms/NisarRun.h"
namespace pipeline7 {
QString radar(const Request &, Control &, Progress);
QString sentinel(const Request &, Control &, Progress);
static QString alosStep(const Request &j, Control &ctl, Progress tick) {
  static const QMap<QString, int> ids{{"import", 0},   {"register_ifg", 1},
                                      {"diff_ifg", 6}, {"filter", 2},
                                      {"unwrap", 3},   {"geocode", 4}};
  alosflow::Job job;
  job.task = ids.value(j.step(), -1);
  job.a = j.input;
  job.b = j.secondary;
  job.pol = j.pol;
  job.parent = j.output;
  auto v = j.options;
  job.dem = v["dem"].toString();
  job.geoid = v["geoid"].toString();
  job.strictPower = true;
  job.height = v["height"].toDouble(1500);
  job.radius = v["radius"].toInt(48);
  job.multi = v["multi"].toBool(true);
  job.maxRegions = v["maxRegions"].toInt(4096);
  job.rangeLooks = v["range"].toInt(1);
  job.azLooks = v["azimuth"].toInt(5);
  job.roi = j.roi();
  job.fullScene = job.roi.isEmpty();
  job.alpha = v["alpha"].toDouble(.6);
  job.patch = v["window"].toInt(32);
  job.filterGrid = v["grid"].toInt();
  job.adaptiveFilter = v["adaptive"].toBool(true);
  job.powerCoherence = v["power"].toBool(true);
  job.terrainSlope = v["slope"].toBool(true);
  job.threshold = v["threshold"].toDouble(.3);
  job.looks = v["looks"].toDouble(10);
  job.autoLooks = v["autoLooks"].toBool();
  job.minArea = v["minArea"].toInt(100);
  job.tile = v["tile"].toInt();
  job.halo = v["halo"].toInt(128);
  job.workers = v["workers"].toInt(16);
  job.componentCost = v["cost"].toInt(300);
  compute::Live live;
  compute::Bind bind(job.task == 3 ? &live : nullptr);
  return alosflow::run(job, ctl.stop, [&](int n) { tick(n, j.key); });
}
QString execute(const Request &j, Control &ctl, Progress tick) {
  j.validate(false);
  check(!ctl.stop, "操作已取消");
  check(QFileInfo(j.input).exists() &&
            (j.secondary.isEmpty() || QFileInfo(j.secondary).exists()),
        "输入不存在");
  if (!j.output.isEmpty())
    check(QDir().mkpath(j.output), "输出目录不可用");
  if (j.sensor() == "ALOS1")
    return alosStep(j, ctl, tick);
  if (j.key == "NISAR/import") {
    auto v = j.options;
    auto param = v["frequency"].toString() + " " + j.pol + " " +
                 QString::number(v["threshold"].toDouble(.3), 'g', 16);
    return nisar68::execute(1, j.input, {}, j.output, param, v["sign"].toInt(),
                            {}, {})
        .value("qsar")
        .toString();
  }
  if (j.step() == "filter" || j.step() == "unwrap")
    return radar(j, ctl, tick);
  check(j.sensor() == "S1", "没有匹配的处理服务");
  return sentinel(j, ctl, tick);
}
} // namespace pipeline7
