#pragma once
#include "services/Unified/Operation.h"

namespace pipeline7 {
struct NisarAdapter {
  static QString sensor() { return "NISAR"; }
  static Operations operations() {
    return {
      {"import",
       {"导入 RIFG / RUNW / GUNW", {"frequency", "threshold", "sign"}}},
      {"filter",
       {"RIFG 滤波", {"roi", "amplitude", "alpha", "window", "threshold"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
