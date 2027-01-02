#pragma once
#include "services/Unified/Request.h"
namespace pipeline7 {
inline bool dependsOnPrevious(const Request &r) {
  return r.input == "$prev" || r.secondary == "$prev";
}
inline QString linkError(const Request &prior, const Request &next) {
  if (!dependsOnPrevious(next)) return {};
  const auto spec = registry().value(next.key);
  const auto context = prior.key + " → " + next.key + "  ";
  if (prior.sensor() != next.sensor()) return context + "卫星不一致";
  if (!spec.upstream.contains(prior.step())) return context + "上一步成果类型不适用";
  if (registry().value(prior.key).singleChannel && prior.pol != next.pol)
    return context + "上下游极化不一致";
  if (!spec.requiredPriorFlag.isEmpty() && !prior.options.value(spec.requiredPriorFlag).toBool())
    return context + "上一步需要启用 " + spec.requiredPriorFlag + "（含质量层的地图 QSAR）";
  return {};
}
inline bool resolvePrevious(Request &r, const QString &path) {
  if (!dependsOnPrevious(r))
    return true;
  if (path.isEmpty())
    return false;
  if (r.input == "$prev")
    r.input = path;
  if (r.secondary == "$prev")
    r.secondary = path;
  return true;
}
} // namespace pipeline7
