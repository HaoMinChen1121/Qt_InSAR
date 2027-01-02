#pragma once
#include "io/HDF5/NisarReader.h"
#include <QDateTime>
namespace nisar68 {
// Inspect optional correction cubes without loading the full product or
// interpreting a LUT on a different grid as a displacement image.
inline QJsonObject correctionInfo(Reader &r, QString path) {
  QJsonObject info{{"path", path}};
  try {
    auto d = r.dataset(path);
    auto shape = Reader::dims(d);
    QJsonArray sizes;
    for (auto n : shape)
      sizes.append(double(n));
    info["shape"] = sizes;
    if (shape.empty()) {
      info["value"] = r.text(path);
      return info;
    }
    if (shape.size() > 3)
      return info;
    std::vector<hsize_t> start, count;
    size_t size = 1;
    for (auto n : shape) {
      if (!n)
        return info;
      hsize_t m = n > 16 ? 16 : n;
      count.push_back(m);
      start.push_back((n - m) / 2);
      size *= m;
    }
    Handle space(H5Dget_space(d), H5Sclose),
        mem(H5Screate_simple(int(count.size()), count.data(), nullptr),
            H5Sclose);
    std::vector<double> v(size);
    Reader::require(H5Sselect_hyperslab(space, H5S_SELECT_SET, start.data(),
                                        nullptr, count.data(), nullptr) >= 0 &&
                        H5Dread(d, H5T_NATIVE_DOUBLE, mem, space, H5P_DEFAULT,
                                v.data()) >= 0,
                    path);
    r.filterFill(d, path, H5T_NATIVE_DOUBLE, v, double(NAN));
    int finite = 0;
    double sum = 0;
    for (double x : v)
      if (std::isfinite(x)) {
        sum += x;
        finite++;
      }
    info["center_samples"] = int(size);
    info["finite"] = finite;
    if (finite)
      info["center_mean_native_units"] = sum / finite;
  } catch (const std::exception &e) {
    info["warning"] = QString::fromUtf8(e.what());
  }
  return info;
}
inline QJsonObject physics(Reader &r, QString f, QString pol, int sign,
                           const QJsonObject &result) {
  QString grid = r.root +
                 (r.kind == "GUNW" ? "/grids/frequency" : "/swaths/frequency") +
                 f;
  QString base =
      grid + (r.kind == "GUNW" ? "/unwrappedInterferogram" : "/interferogram");
  QString layer = base + "/" + pol;
  QJsonObject o{{"corrections_applied_by_export", false}};
  double hz = 0;
  for (auto group : {grid, base, layer})
    for (QString key : {"/centerFrequency", "/processedCenterFrequency"}) {
      if (!r.has(group + key))
        continue;
      double val = r.scalar(group + key);
      Reader::require(val >= 1e9 && val <= 2e9,
                      "LSAR 中心频率超出 L 波段，请检查单位 Hz");
      Reader::require(!hz || std::abs(val - hz) <= hz * 1e-7,
                      "同频组中心频率冲突");
      if (!hz) {
        hz = val;
        o["frequency_path"] = group + key;
      }
    }
  if (hz) {
    double lambda = 299792458. / hz;
    o["center_frequency_hz"] = hz;
    o["wavelength_m"] = lambda;
    o["cycle_mm"] = lambda * 500;
    if (r.kind != "RIFG") {
      Reader::require(std::abs(result["wavelength_m"].toDouble() - lambda) <
                              1e-10 &&
                          (sign == 1 || sign == -1),
                      "LOS 波长或符号不一致");
      o["mm_per_rad"] = sign * 1000 * lambda / (4 * 3.141592653589793);
      // ISCE3 Crossmul.cpp uses reference * conj(secondary).
      auto time = [&](QString name) {
        QString path = r.id + name + "ZeroDopplerStartTime";
        if (!r.has(path))
          return QDateTime();
        QString s = r.text(path);
        if (!s.endsWith('Z') && !s.mid(10).contains('+') &&
            !s.mid(10).contains('-'))
          s += "Z";
        return QDateTime::fromString(s, Qt::ISODate);
      };
      auto a = time("reference"), b = time("secondary");
      int expected =
          (!a.isValid() || !b.isValid() || a == b) ? 0 : (a < b ? -1 : 1);
      o["convention"] =
          "ISCE3 ref * conj(sec), early to late, positive toward satellite";
      o["expected_sign"] = expected;
      o["sign_status"] = !expected          ? "时序未知，需核实"
                         : sign == expected ? "符合 ISCE3 时序约定"
                                            : "警告：与 ISCE3 时序约定相反";
    }
  } else
    Reader::require(r.kind == "RIFG", "缺少中心频率");
  QJsonArray layers;
  auto inv = result["source"].toObject()["layers"].toObject();
  for (auto it = inv.begin(); it != inv.end(); ++it) {
    QString p = "/" + it.key();
    if (!(p.startsWith(layer + "/") || p.startsWith(r.root + "/metadata/")))
      continue;
    if (p.contains("ionosph", Qt::CaseInsensitive) ||
        p.contains("troposph", Qt::CaseInsensitive))
      layers.append(correctionInfo(r, p));
  }
  o["corrections"] = layers;
  return o;
}
} // namespace nisar68
