#pragma once
#include "services/Unified/Operation.h"

namespace pipeline7 {
struct NisarAdapter {
  static QString sensor() { return "NISAR"; }
  static Operations operations() {
    return {
      {"import",
       {"导入 RIFG / RUNW / GUNW", {"frequency", "threshold", "sign"}}},
      {"los", {"RUNW / GUNW 参考区 LOS", {"frequency", "threshold", "sign", "roi"}}},
      {"filter",
       {"RIFG 滤波", {"roi", "amplitude", "alpha", "window", "threshold"}, false, {"import"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea", "mcf", "diagnostics"}, false, {"filter"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
