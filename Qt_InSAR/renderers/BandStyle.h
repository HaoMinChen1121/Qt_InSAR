#pragma once
#include <QColor>
#include <QJsonObject>
#include <QPair>
#include <algorithm>
#include <cmath>
namespace bandStyle {
inline double limit(QJsonObject b) {
  double v =
      std::max(std::abs(b["p02"].toDouble()), std::abs(b["p98"].toDouble()));
  return v > 0 ? v : 1.;
}
enum class Style { None, Wrapped, Coherence, Components, Los, Unwrapped };
inline QColor classColor(double id) {
  return QColor::fromHsv(int(std::fmod(id * 137.507764, 360.)), 180, 214);
}
inline QPair<double, double> limits(const QJsonObject &b) {
  if (b["name"] == "coherence")
    return {0., 1.};
  if (b["name"] == "los_mm")
    return {-limit(b), limit(b)};
  double lo = b["p02"].toDouble(-1), hi = b["p98"].toDouble(1);
  if (hi <= lo) {
    lo -= 1;
    hi += 1;
  }
  return {lo, hi};
}
inline QRgb pixel(Style style, double v, double lo, double hi) {
  if (!std::isfinite(v))
    return 0;
  if (style == Style::Wrapped) {
    constexpr double pi = 3.141592653589793;
    return QColor::fromHsv(
               (qRound(std::remainder(v, 2 * pi) * 180 / pi) + 180) % 360, 225,
               235)
        .rgb();
  }
  if (style == Style::Components) {
    if (v <= 0 || std::floor(v) != v)
      return 0;
    return classColor(v).rgb();
  }
  auto mix = [](QRgb a, QRgb b, double t) {
    auto channel = [t](int x, int y) { return qRound(x + (y - x) * t); };
    return qRgb(channel(qRed(a), qRed(b)), channel(qGreen(a), qGreen(b)),
                channel(qBlue(a), qBlue(b)));
  };
  if (style == Style::Los) {
    const double limit = std::max(std::abs(lo), std::abs(hi));
    return mix(qRgb(255, 255, 255),
               v < 0 ? qRgb(33, 102, 172) : qRgb(178, 24, 43),
               limit > 0 ? std::min(1., std::abs(v) / limit) : 0.);
  }
  const double t = style == Style::Coherence ? std::clamp(v, 0., 1.)
                   : hi > lo ? std::clamp((v - lo) / (hi - lo), 0., 1.)
                             : .5;
  const QRgb ramp[] = {qRgb(68, 1, 84), qRgb(59, 82, 139), qRgb(33, 145, 140),
                       qRgb(94, 201, 98), qRgb(253, 231, 37)};
  const int i = std::min(3, int(t * 4));
  return mix(ramp[i], ramp[i + 1], t * 4 - i);
}

inline Style fromRole(const QString &role, const QString &unit) {
  if (role == "wrapped")
    return Style::Wrapped;
  if (role == "unwrapped")
    return Style::Unwrapped;
  if (role == "coherence")
    return Style::Coherence;
  if (role == "components")
    return Style::Components;
  if (role == "los" && unit == "mm")
    return Style::Los;
  return Style::None;
}
} // namespace bandStyle
