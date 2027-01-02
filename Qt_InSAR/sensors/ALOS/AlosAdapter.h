#pragma once
#include "domain/Operation.h"

namespace pipeline7 {
struct AlosAdapter {
  static QString sensor() { return "ALOS1"; }
  static Operations operations() {
    return {
      {"import", {"导入 CEOS", {}, false, {}, false}},
      {"register_ifg",
       {"配准与干涉", {"range", "azimuth", "roi", "height", "radius", "center", "seed", "dem", "geoid"}, true, {"import"}}},
      {"diff_ifg", {"常高干涉图转差分干涉图", {"dem", "geoid"}, false, {"register_ifg"}}},
      {"filter",
       {"滤波",
        {"alpha", "window", "threshold", "grid", "adaptive", "power", "slope",
         "multi"}, false, {"register_ifg", "diff_ifg"}}},
      {"unwrap",
       {"解缠",
        {"threshold", "looks", "minArea", "tile", "halo", "workers",
         "autoLooks", "cost", "maxRegions"}, false, {"filter"}}},
      {"geocode", {"椭球高 DEM 地理编码", {"dem", "qualityBands"}, false, {"unwrap"}}},
      {"los", {"地图参考区 LOS", mapLosFields(), false, {"geocode"}, true, "qualityBands"}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
