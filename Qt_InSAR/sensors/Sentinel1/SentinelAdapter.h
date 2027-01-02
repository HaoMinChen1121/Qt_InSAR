#pragma once
#include "services/Unified/Operation.h"

namespace pipeline7 {
struct SentinelAdapter {
  static QString sensor() { return "S1"; }
  static Operations operations() {
    return {
      {"register", {"配准", {"dem"}, true, {}, false}},
      {"ifg", {"干涉", {"range", "azimuth"}, true, {"register"}, false}},
      {"diff_ifg", {"差分干涉", {"range", "azimuth", "dem"}, true, {"register"}, false}},
      {"filter", {"滤波", {"alpha", "window", "threshold"}, false, {"ifg", "diff_ifg"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea", "mcf", "diagnostics"}, false, {"filter"}}},
      {"geocode", {"解缠相位地理编码", {"interpolate"}, false, {"unwrap"}}},
      {"los", {"LOS 位移", {"roi", "grade"}, false, {"geocode"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
