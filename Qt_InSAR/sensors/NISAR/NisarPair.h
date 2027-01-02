#pragma once
#include <QDir>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <complex>
#include <gdal_priv.h>
#include <memory>
#include <stdexcept>
#include <vector>

namespace nisar68 {
namespace pair_detail {
using C = std::complex<float>;
using V = std::vector<C>;
inline bool good(C z) {
  const float m = std::abs(z);
  return std::isfinite(m) && m > 0;
}
inline V texture(const V &z, int n, int m) {
  double sum = 0, sq = 0;
  int count = 0;
  for (C v : z)
    if (good(v)) {
      double x = std::log(std::abs(v));
      sum += x;
      sq += x * x;
      ++count;
    }
  if (count * 2 < n * n)
    throw std::runtime_error("Insufficient valid RSLC samples");
  double mean = sum / count,
         sigma = std::sqrt(std::max(0., sq / count - mean * mean));
  if (sigma < 1e-5)
    throw std::runtime_error("No amplitude texture for registration");
  V t(m * m);
  for (int i = 0; i < n * n; ++i)
    if (good(z[i]))
      t[i / n * m + i % n] =
          float(std::clamp((std::log(std::abs(z[i])) - mean) / sigma, -4., 4.));
  return t;
}
// Separable radix-2 FFT. Transpose each pass to keep butterflies contiguous.
inline void transform(V &t, int m, bool inverse) {
  V roots(m / 2);
  for (int i = 0; i < m / 2; ++i)
    roots[i] =
        std::polar(1.f, float((inverse ? 2 : -2) * 3.141592653589793 * i / m));
  for (int pass = 0; pass < 2; ++pass) {
    for (int r = 0; r < m; ++r) {
      C *p = t.data() + r * m;
      for (int i = 1, j = 0; i < m; ++i) {
        int bit = m / 2;
        for (; j & bit; bit >>= 1)
          j ^= bit;
        j ^= bit;
        if (i < j)
          std::swap(p[i], p[j]);
      }
      for (int len = 2; len <= m; len *= 2)
        for (int i = 0; i < m; i += len)
          for (int k = 0; k < len / 2; ++k) {
            C a = p[i + k], b = p[i + k + len / 2] * roots[k * (m / len)];
            p[i + k] = a + b;
            p[i + k + len / 2] = a - b;
          }
    }
    for (int y = 0; y < m; ++y)
      for (int x = 0; x < y; ++x)
        std::swap(t[y * m + x], t[x * m + y]);
  }
}
struct Match {
  double dy, dx, peak, second;
};
inline Match estimate(const V &a, const V &b, int n) {
  int m = 1;
  while (m < n + n / 4)
    m *= 2;
  auto u = texture(a, n, m), v = texture(b, n, m);
  double aa = 0, bb = 0;
  for (int i = 0; i < m * m; ++i) {
    aa += std::norm(u[i]);
    bb += std::norm(v[i]);
  }
  transform(u, m, false);
  transform(v, m, false);
  for (int i = 0; i < m * m; ++i)
    u[i] *= std::conj(v[i]);
  transform(u, m, true);
  const double scale = 1. / (m * m * std::sqrt(aa * bb));
  auto at = [&](int y, int x) {
    return u[((y + m) % m) * m + (x + m) % m].real() * scale;
  };
  double peak = 0, second = 0;
  int r = 0, c = 0;
  for (int y = -m / 2; y < m / 2; ++y)
    for (int x = -m / 2; x < m / 2; ++x)
      if (at(y, x) > peak) {
        peak = at(y, x);
        r = y;
        c = x;
      }
  if (std::max(std::abs(r), std::abs(c)) >= n / 4)
    throw std::runtime_error("Registration peak outside supported range");
  double sq = 0;
  for (int y = -m / 2; y < m / 2; ++y)
    for (int x = -m / 2; x < m / 2; ++x)
      if (std::abs(y - r) > 3 || std::abs(x - c) > 3) {
        double p = at(y, x);
        second = std::max(second, p);
        sq += p * p;
      }
  if (peak < .08 || peak < 1.2 * second || peak < 6 * std::sqrt(sq) / m)
    throw std::runtime_error("Weak or ambiguous registration peak");
  auto refine = [&](double l, double h) {
    if (2 * peak <= l + h)
      throw std::runtime_error("Flat registration peak");
    return .5 * (h - l) / (2 * peak - l - h);
  };
  return {r + refine(at(r - 1, c), at(r + 1, c)),
          c + refine(at(r, c - 1), at(r, c + 1)), peak, second};
}
inline C cubic(const C *p, float t) {
  return p[1] + .5f * t *
                    (p[2] - p[0] +
                     t * (2.f * p[0] - 5.f * p[1] + 4.f * p[2] - p[3] +
                          t * (3.f * (p[1] - p[2]) + p[3] - p[0])));
}
inline C sample(const V &b, int n, double y, double x) {
  int r = int(std::floor(y)), c = int(std::floor(x));
  if (r < 1 || c < 1 || r + 2 >= n || c + 2 >= n)
    return {};
  C rows[4];
  for (int j = 0; j < 4; ++j) {
    const C *p = b.data() + (r + j - 1) * n + c - 1;
    for (int k = 0; k < 4; ++k)
      if (!good(p[k]))
        return {};
    rows[j] = cubic(p, float(x - c));
  }
  return cubic(rows, float(y - r));
}
inline void writeRaster(QString path, int n, GDALDataType type, void *pixels) {
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  if (!driver || QFileInfo::exists(path))
    throw std::runtime_error("GeoTIFF target unavailable");
  std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
      driver->Create(path.toUtf8().constData(), n, n, 1, type, nullptr),
      GDALClose);
  if (!ds)
    throw std::runtime_error("Cannot create radar raster");
  auto band = ds->GetRasterBand(1);
  if (type != GDT_Byte)
    band->SetNoDataValue(std::numeric_limits<float>::quiet_NaN());
  if (band->RasterIO(GF_Write, 0, 0, n, n, pixels, n, n, type, 0, 0, nullptr) !=
          CE_None ||
      band->FlushCache() != CE_None)
    throw std::runtime_error("Cannot write radar raster");
}
} // namespace pair_detail

inline QJsonObject pairWindow(const std::vector<std::complex<float>> &a,
                              const std::vector<std::complex<float>> &b,
                              int size, const QString &out) {
  using namespace pair_detail;
  const int n = size;
  if (n < 64 || n > 2048 || a.size() != size_t(n * n) || b.size() != a.size())
    throw std::runtime_error("Expected square RSLC windows of size 64 to 2048");
  auto d = estimate(a, b, n);
  V aligned(n * n);
  double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
  int count = 0;
  for (int i = 0; i < n * n; ++i)
    if (good(a[i])) {
      C z = sample(b, n, i / n - d.dy, i % n - d.dx);
      if (!good(z))
        continue;
      aligned[i] = z;
      double x = std::log(std::abs(a[i])), y = std::log(std::abs(z));
      sx += x;
      sy += y;
      xx += x * x;
      yy += y * y;
      xy += x * y;
      ++count;
    }
  if (count < .4 * n * n)
    throw std::runtime_error("Insufficient common coverage");
  double ncc = (count * xy - sx * sy) /
               std::sqrt((count * xx - sx * sx) * (count * yy - sy * sy));
  if (!std::isfinite(ncc) || ncc < .08)
    throw std::runtime_error("Poor alignment");
  float nan = std::numeric_limits<float>::quiet_NaN();
  V ig(n * n, C(nan, nan));
  std::vector<float> phase(n * n, nan), coh(n * n, nan);
  std::vector<unsigned char> mask(n * n);
  count = 0;
  double sum = 0;
  for (int i = 0; i < n * n; ++i)
    if (good(aligned[i])) {
      C cross = a[i] * std::conj(aligned[i]);
      if (!good(cross))
        continue;
      std::complex<double> s{};
      double p = 0, q = 0;
      int support = 0;
      for (int y = std::max(0, i / n - 3); y <= std::min(n - 1, i / n + 3); ++y)
        for (int x = std::max(0, i % n - 3); x <= std::min(n - 1, i % n + 3);
             ++x) {
          int j = y * n + x;
          if (aligned[j] == C{})
            continue;
          std::complex<double> u = a[j], v = aligned[j];
          s += u * std::conj(v);
          p += std::norm(u);
          q += std::norm(v);
          ++support;
        }
      if (support < 24)
        continue;
      ig[i] = cross;
      phase[i] = std::arg(cross);
      coh[i] = float(std::min(1., std::abs(s) / std::sqrt(p * q)));
      mask[i] = 1;
      ++count;
      sum += coh[i];
    }
  if (count < .4 * n * n)
    throw std::runtime_error("Insufficient coherence support");
  GDALAllRegister();
  QDir dir(out);
  writeRaster(dir.filePath("interferogram.tif"), n, GDT_CFloat32, ig.data());
  writeRaster(dir.filePath("wrappedPhase.tif"), n, GDT_Float32, phase.data());
  writeRaster(dir.filePath("coherence.tif"), n, GDT_Float32, coh.data());
  writeRaster(dir.filePath("validMask.tif"), n, GDT_Byte, mask.data());
  return {{"secondary_shift_row_px", d.dy},
          {"secondary_shift_col_px", d.dx},
          {"peak", d.peak},
          {"second_peak", d.second},
          {"amplitude_ncc", ncc},
          {"valid_fraction", double(count) / (n * n)},
          {"mean_coherence", sum / count},
          {"method",
           "Global log-amplitude correlation, cubic resampling, 7x7 coherence"},
          {"geometry",
           "Reference radar pixels, unflattened, no terrain correction"},
          {"convention", "reference * conj(shifted secondary), radians"}};
}
} // namespace nisar68
