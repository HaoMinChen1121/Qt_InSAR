#pragma once
#include "services/Unified/Operation.h"

namespace pipeline7 {
struct AlosAdapter {
  static QString sensor() { return "ALOS1"; }
  static Operations operations() {
    return {
      {"import", {"导入 CEOS", {}}},
      {"register_ifg",
       {"配准与干涉", {"range", "azimuth", "roi", "height", "radius"}, true}},
      {"diff_ifg", {"常高干涉图转差分干涉图", {"dem", "geoid"}}},
      {"filter",
       {"滤波",
        {"alpha", "window", "threshold", "grid", "adaptive", "power", "slope",
         "multi"}}},
      {"unwrap",
       {"解缠",
        {"threshold", "looks", "minArea", "tile", "halo", "workers",
         "autoLooks", "cost", "maxRegions"}}},
      {"geocode", {"椭球高 DEM 地理编码", {"dem", "qualityBands"}}},
      {"los", {"地图参考区 LOS", {"roi", "grade"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
