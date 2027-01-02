#pragma once
#include "services/Unified/Operation.h"

namespace pipeline7 {
struct SentinelAdapter {
  static QString sensor() { return "S1"; }
  static Operations operations() {
    return {
      {"register", {"配准", {"dem"}, true}},
      {"ifg", {"干涉", {"range", "azimuth"}, true}},
      {"diff_ifg", {"差分干涉", {"range", "azimuth", "dem"}, true}},
      {"filter", {"滤波", {"alpha", "window", "threshold"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea", "mcf", "diagnostics"}}},
      {"geocode", {"解缠相位地理编码", {"interpolate"}}},
      {"los", {"LOS 位移", {"roi", "grade"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
