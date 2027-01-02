#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QVariant>
#include <cmath>
namespace nisar68 {
// Frozen observations from the user's 6.8.11 XJ screenshots. Compare
// like-for-like only. A difference is a review flag, never a calibration.
inline QJsonObject xjBaseline(QJsonObject m, QJsonArray bands) {
  struct Scene {
    QString kind;
    int width, height, count;
    double low, high, cl, ch, ll, lh;
  };
  const Scene cases[] = {{"GUNW", 4428, 4365, 8259959, -2.85766, 4.03243,
                          .148818, .950028, -78.2755, 55.4715},
                         {"RUNW", 3982, 3420, 10553398, -2.81932, 4.06053,
                          .0976364, .955684, -78.821, 54.7271},
                         {"RIFG", 9292, 9120, 71192709, -2.96262, 2.96765,
                          .112108, .965613, 0, 0}};
  auto num = [&](QString k) { return m[k].toVariant().toInt(); };
  if (num("trackNumber") != 63 || num("frameNumber") != 68 ||
      m["frequency"] != "A" || m["polarization"] != "HH" ||
      m["orbitPassDirection"].toString().toLower() != "descending" ||
      !m["referenceZeroDopplerStartTime"].toString().startsWith(
          "2026-12-03T13:53:07") ||
      !m["secondaryZeroDopplerStartTime"].toString().startsWith(
          "2026-12-15T13:53:08"))
    return {};
  for (const auto &s : cases)
    if (m["product"] == s.kind) {
      QJsonObject o{{"baseline", "XJ-001 V6.8.11 UI"},
                    {"status", "参数不同，跳过"}};
      bool rifg = s.kind == "RIFG";
      if (std::abs(m["coherence_threshold"].toDouble() - .30) > 1e-8 ||
          (!rifg && (num("sign") != -1 || m.contains("reference_roi") ||
                     num("reference_pixels") > 0)))
        return o;
      QJsonObject obs;
      for (auto b : bands)
        obs[b.toObject()["name"].toString()] = b;
      QJsonArray changes;
      auto test = [&](QString k, double expected, double actual, double tol) {
        if (!std::isfinite(actual) || std::abs(actual - expected) > tol)
          changes.append(QJsonObject{{"metric", k},
                                     {"expected", expected},
                                     {"observed", actual},
                                     {"tolerance", tol}});
      };
      auto pair = [&](QString key, double l, double h, double tol) {
        auto b = obs[key].toObject();
        test(key + ".width", s.width, b["width"].toInt(), 0);
        test(key + ".height", s.height, b["height"].toInt(), 0);
        test(key + ".p02", l, b["p02"].toDouble(NAN), tol);
        test(key + ".p98", h, b["p98"].toDouble(NAN), tol);
      };
      test("valid_pixels", s.count, num("valid_pixels"), 0);
      pair(rifg ? "wrapped_phase_rad" : "unwrapped_phase_rad", s.low, s.high,
           .00001);
      pair("coherence", s.cl, s.ch, .000001);
      if (!rifg)
        pair("los_mm", s.ll, s.lh, .001);
      o["changes"] = changes;
      o["status"] =
          changes.isEmpty() ? "与截图基准一致" : "与截图存在差异，需复核";
      return o;
    }
  return {};
}
} // namespace nisar68
