#pragma once
#include "domain/Operation.h"

namespace pipeline7 {
struct NisarAdapter {
  static QString sensor() { return "NISAR"; }
  static Operations operations() {
    return {
      {"import",
       {"导入 RIFG / RUNW / GUNW", {"frequency", "threshold", "sign"}}},
      {"los", {"RUNW / GUNW 参考区 LOS", {"frequency", "threshold", "sign", "roi", "reference", "dem"}}},
      {"filter",
       {"RIFG 滤波", {"roi", "looksRoi", "amplitude", "saveComplex", "alpha", "window", "threshold"}, false, {"import"}}},
      {"unwrap", {"雷达解缠", {"looks", "threshold", "minArea", "mcf", "diagnostics", "roi"}, false, {"filter"}}}};
  }
  static QString process(const Request &, Control &, Progress);
};
} // namespace pipeline7
