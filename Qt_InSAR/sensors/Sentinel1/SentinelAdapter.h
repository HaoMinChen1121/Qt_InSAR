#pragma once
#include "domain/Operation.h"

namespace pipeline7 {
struct SentinelAdapter {
  static QString sensor() { return "S1"; }
  static Operations operations() {
    const QStringList ifg{"range","azimuth","swaths","gridMode","epsg","gridReference",
                          "flatEarth","phaseAlign","azimuthRamp","prefilter","visualization",
                          "legacyPerIw","prefix","dem"};
    return {
      {"register", {"配准", {"dem","prefix"}, true, {}, false}},
      {"ifg", {"干涉", ifg, true, {"register"}, false}},
      {"diff_ifg", {"差分干涉", ifg, true, {"register"}, false}},
      {"filter", {"滤波", {"alpha", "window", "threshold", "saveComplex"}, false, {"ifg", "diff_ifg"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea", "mcf", "diagnostics", "snaphu", "concentration", "mask"}, false, {"filter"}}},
      {"geocode", {"解缠相位地理编码", {"interpolate"}, false, {"unwrap"}}},
      {"los", {"LOS 位移", mapLosFields(), false, {"geocode"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
