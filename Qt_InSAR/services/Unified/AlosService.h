#pragma once
#include "domain/params/ProcessingParameters.h"
#include "sensors/ALOS/AlosFlow.h"
#include "core/Compute/Compute.h"

namespace pipeline7 {
// Manual seed, ROI scope and product selection are caller-owned. Applying
// a partial option set never resets them. Preserve RC3.1 workflow defaults.
inline void applyAlosOptions(alosflow::Job &job, const QJsonObject &v) {
  const auto defaults = parameters::defaultsFor("ALOS1/");
  auto option = [&](const QString &key) {
    return v.contains(key) ? v.value(key) : defaults.value(key);
  };
  job.dem = v["dem"].toString();
  job.geoid = v["geoid"].toString();
  job.qualityBands = option("qualityBands").toBool();
  job.strictPower = true;
  job.height = option("height").toDouble();
  job.radius = option("radius").toInt();
  job.multi = option("multi").toBool();
  job.maxRegions = option("maxRegions").toInt();
  job.rangeLooks = option("range").toInt();
  job.azLooks = option("azimuth").toInt();
  parameters::commonAlos(v, job.alpha, job.patch, job.threshold, job.looks, job.minArea);
  job.filterGrid = option("grid").toInt();
  job.adaptiveFilter = option("adaptive").toBool();
  job.powerCoherence = option("power").toBool();
  job.terrainSlope = option("slope").toBool();
  job.autoLooks = option("autoLooks").toBool();
  job.tile = v["tile"].toInt();
  job.halo = option("halo").toInt();
  job.workers = option("workers").toInt();
  job.componentCost = option("cost").toInt();
}
inline QString runAlos(const alosflow::Job &job, std::atomic_bool &stop,
                       compute::Live *live, std::function<void(int)> progress) {
  compute::Bind bind(job.task == 3 ? live : nullptr);
  return alosflow::run(job, stop, std::move(progress));
}
} // namespace pipeline7
