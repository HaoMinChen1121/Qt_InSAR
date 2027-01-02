#pragma once
#include "sensors/ALOS/AlosGeometry.h"
#include "algorithms/Terrain/TerrainRaster.h"
#include <QFileInfo>
#include <QPointF>
#include <QRect>
namespace alos698 {
// Solve DEM(ground(range,time,h))-h=0. Never accept a discontinuity
// merely because the bracket is small.
template <class F> bool solve(F eval, double start, double &z, int &method) {
  double prev = 0, old = start, lo = 0, hi = 0, fl = 0;
  bool bracket = false;
  z = start;
  method = 0;
  for (int i = 0; i < 18; ++i) {
    double f;
    if (!eval(z, f))
      break;
    if (std::abs(f) <= .25)
      return true;
    if (i && prev * f < 0) {
      lo = old;
      hi = z;
      fl = prev;
      bracket = true;
      break;
    }
    double step = i && std::abs(f) > std::abs(prev) * .75 ? .55 : 1.;
    old = z;
    prev = f;
    z += step * f;
  }
  method = 1;
  if (!bracket) {
    bool have = false;
    for (int i = 0; i <= 40; ++i) {
      double h = -1000 + i * 250., f;
      if (!eval(h, f)) {
        have = false;
        continue;
      }
      if (std::abs(f) <= .25) {
        z = h;
        return true;
      }
      if (have && prev * f < 0 &&
          (!bracket ||
           std::abs(h - 125 - start) < std::abs((lo + hi) / 2 - start))) {
        lo = old;
        hi = h;
        fl = prev;
        bracket = true;
      }
      have = true;
      old = h;
      prev = f;
    }
  }
  if (!bracket)
    return false;
  for (int i = 0; i < 25; ++i) {
    z = (lo + hi) * .5;
    double f;
    if (!eval(z, f))
      return false;
    if (std::abs(f) <= .25)
      return true;
    if (fl * f > 0) {
      lo = z;
      fl = f;
    } else
      hi = z;
  }
  return false;
}
struct Surface {
  const alosgeo::Model *a, *b;
  terrain::Raster dem, geoid;
  bool orth = false;
  double initial = 0;
  int samples = 0, success = 0, bracket = 0, failed = 0;
  QString datum, warning;
  bool elevation(double x, double y, double &h) {
    double n = 0;
    if (!dem.sample(true, x, y, 0, h) ||
        (orth && !geoid.sample(true, x, y, 0, n)))
      return false;
    h += n;
    return std::isfinite(h) && h >= -1000 && h <= 9000;
  }
  void init(QString path, QString grid, QRect roi, double height) {
    OGRSpatialReference geo;
    geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    alosgeo::require(geo.importFromEPSG(4326) == OGRERR_NONE &&
                         dem.open(path, &geo),
                     "无法打开 DEM 或转换水平坐标");
    auto ev = dem.m.evidence;
    orth = !grid.isEmpty();
    alosgeo::require(!(ev.ellipsoid && ev.orthometric) &&
                         (!orth || QFileInfo(path).canonicalFilePath() !=
                                       QFileInfo(grid).canonicalFilePath()),
                     "DEM 高程声明冲突或起伏格网与 DEM 相同");
    warning = ev.ellipsoid || ev.orthometric
                  ? QString()
                  : QString("垂直基准未声明，请核实原始高程及起伏改正记录");
    if (orth)
      warning += " 请核对起伏模型与正高基准及符号 H+N";
    alosgeo::require(
        !ev.bad && !(ev.ellipsoid && orth) && (!ev.orthometric || orth),
        "高程基准冲突，正高需匹配的大地水准面起伏格网，椭球高请留空");
    if (orth)
      alosgeo::require(geoid.open(grid, &geo), "无法读取起伏格网");
    auto metric = [](const terrain::Raster &r) {
      return QStringList{"", "m", "metre", "meter", "metres", "meters"}
          .contains(r.m.unit.trimmed().toLower());
    };
    alosgeo::require(metric(dem) && (!orth || metric(geoid)),
                     "DEM 和起伏格网必须以米为单位");
    datum = orth           ? "H + N (user supplied geoid, metres)"
            : ev.ellipsoid ? "ellipsoid"
                           : "assumed ellipsoid (verify)";
    std::vector<double> h;
    for (int j = 0; j < 17; j++)
      for (int i = 0; i < 17; i++) {
        double lon, lat, z;
        if (a->ground(roi.x() + (roi.width() - 1) * i / 16.,
                      roi.y() + (roi.height() - 1) * j / 16., height, lon,
                      lat) &&
            elevation(lon, lat, z))
          h.push_back(z);
      }
    samples = int(h.size());
    alosgeo::require(
        samples > 0,
        "DEM 预检 289 点均无有效高程，请检查覆盖、NoData 和起伏格网");
    std::sort(h.begin(), h.end());
    initial = h[h.size() / 2];
  }
  QPointF point(double x, double y, double base, bool terrainMode, int &code,
                double *outHeight = nullptr) {
    double z = base, lon, lat, c, r;
    code = 4;
    if (terrainMode) {
      int method = 0;
      bool initialMissing = false;
      auto eval = [&](double t, double &f) {
        double h;
        if (!a->ground(x, y, t, lon, lat)) {
          code = 4;
          return false;
        }
        if (!elevation(lon, lat, h)) {
          if (t == initial)
            initialMissing = true;
          code = 2;
          return false;
        }
        f = h - t;
        code = 3;
        return true;
      };
      if (!solve(eval, initial, z, method)) {
        if (initialMissing)
          code = 2;
        ++failed;
        return {NAN, NAN};
      }
      ++success;
      bracket += method;
    }
    code = 4;
    if (!a->ground(x, y, z, lon, lat) || !b->radar(lon, lat, z, c, r) ||
        !(std::abs(c) < 1e7 && std::abs(r) < 1e7))
      return {NAN, NAN};
    code = 0;
    if (outHeight)
      *outHeight = z;
    return {c - x, r - y};
  }
};
} // namespace alos698
