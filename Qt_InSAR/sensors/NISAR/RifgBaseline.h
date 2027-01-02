#pragma once
#include "products/Stage.h"
#include "domain/params/FilterParams.h"
#include <cmath>
namespace rifg {
inline QJsonObject baseline(const FilterParams &p, const QJsonObject &qa) {
  auto m =
      stage::read(p.inputProductId)["metadata"].toObject()["nisar"].toObject();
  QJsonObject result{{"baseline", "XJ-001 RIFG 6.8.13"},
                     {"status", "非匹配场景或参数"}};
  if (p.rifgAmplitude || p.rifgWindow != QRect(0, 0, 9292, 9120) ||
      p.polarization != "HH" || m["frequency"] != "A" ||
      m["trackNumber"].toVariant().toInt() != 63 ||
      m["frameNumber"].toVariant().toInt() != 68 ||
      !m["referenceZeroDopplerStartTime"].toString().startsWith(
          "2026-12-03T13:53:07") ||
      !m["secondaryZeroDopplerStartTime"].toString().startsWith(
          "2026-12-15T13:53:08") ||
      std::abs(m["coherence_threshold"].toDouble() - .3) > 1e-7 ||
      std::abs(p.coherenceThreshold - .3) > 1e-7 ||
      std::abs(p.goldsteinAlpha - .6) > 1e-7 || p.goldsteinWindowSize != 32)
    return result;
  QJsonObject expected{{"commonCells", 56504575},
                       {"inputNonzero", 71192709},
                       {"commonPixels", 71192709},
                       {"residuesBefore", 92720},
                       {"residuesAfter", 40681},
                       {"residueReductionPercent", 56.124892148403795},
                       {"cellEdgeRmsAfterRad", 0.2997918300688167},
                       {"cellEdgeRmsBeforeRad", 0.47060464570237215},
                       {"wrappedChangeRmseRad", 0.18822012037912592}};
  QJsonObject diff;
  for (auto it = expected.begin(); it != expected.end(); ++it) {
    auto x = qa[it.key()];
    if (!x.isDouble() || std::abs(x.toDouble() - it.value().toDouble()) > 1e-6)
      diff[it.key()] = QJsonObject{
          {"expected", it.value()},
          {"actual", x.isDouble() ? x : QJsonValue(QJsonValue::Null)}};
  }
  result["changes"] = diff;
  result["status"] = diff.isEmpty() ? "匹配历史报告" : "差异待复核";
  return result;
}
} // namespace rifg
