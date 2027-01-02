#pragma once
#include "sensors/ALOS/AlosSurface.h"
#include <map>
#include "sensors/ALOS/AlosGeometry.h"
#include "sensors/NISAR/NisarPair.h" // existing native separable radix-2 transform
#include "algorithms/Terrain/TerrainRaster.h"
#include <QFile>
#include <QRect>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <array>
#include <atomic>
#include <functional>

namespace alos {
namespace pair690 {
using C = std::complex<float>;
using Data = std::vector<C>;
using Dataset = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
inline void require(bool ok, const char *msg) {
  if (!ok)
    throw std::runtime_error(msg);
}
inline bool good(C z) {
  return std::isfinite(z.real()) && std::isfinite(z.imag()) && z != C{};
}
inline QRect bounds(GDALDataset *ds) {
  return {0, 0, ds->GetRasterXSize(), ds->GetRasterYSize()};
}
inline Dataset openSlc(QString path) {
  Dataset d((GDALDataset *)GDALOpen(path.toUtf8(), GA_ReadOnly), GDALClose);
  require(d && d->GetRasterCount() == 1 &&
              d->GetRasterBand(1)->GetRasterDataType() == GDT_CFloat32 &&
              !d->GetSpatialRef(),
          "ALOS 配准需要单波段雷达坐标 CFloat32 复数影像");
  return d;
}
inline Data read(GDALDataset *d, QRect box) {
  int w = box.width(), h = box.height();
  require(w > 0 && h > 0 && qint64(w) * h <= 16000000, "ALOS 局部偏移变化过大");
  Data out(w * h);
  QRect s = box.intersected(bounds(d));
  if (s.isEmpty())
    return out;
  auto b = d->GetRasterBand(1);
  int offset = (s.y() - box.y()) * w + s.x() - box.x();
  require(b->RasterIO(GF_Read, s.x(), s.y(), s.width(), s.height(),
                      out.data() + offset, s.width(), s.height(), GDT_CFloat32,
                      sizeof(C), w * sizeof(C)) == CE_None,
          "ALOS 复数读取失败");
  if (!(b->GetMaskFlags() & GMF_ALL_VALID)) {
    std::vector<unsigned char> mask(s.width() * s.height());
    auto mb = b->GetMaskBand();
    require(mb && mb->RasterIO(GF_Read, s.x(), s.y(), s.width(), s.height(),
                               mask.data(), s.width(), s.height(), GDT_Byte, 0,
                               0) == CE_None,
            "ALOS 有效掩膜读取失败");
    for (int y = 0; y < s.height(); ++y)
      for (int x = 0; x < s.width(); ++x)
        if (!mask[y * s.width() + x])
          out[offset + w * y + x] = {};
  }
  return out;
}
struct Tie {
  double u, v, x, y, peak;
};
// A zero-mean template and integrated target moments yield a separate
// normalization at each candidate displacement. Invalid samples are filled
// only inside the matching computation; no synthetic data reach the output.
inline bool match(GDALDataset *ref, GDALDataset *sec, int x, int y, int dx,
                  int dy, int n, int r, Tie &tie) {
  int side = n + 2 * r, m = 1;
  while (m < side)
    m *= 2;
  auto a = read(ref, {x - n / 2, y - n / 2, n, n});
  auto b = read(sec, {x + dx - side / 2, y + dy - side / 2, side, side});
  Data u(m * m), v(m * m);
  auto texture = [&](Data &data, int len, Data &z, double frac) {
    double sum = 0, sq = 0;
    int count = 0;
    for (auto &p : data)
      if (good(p)) {
        double q = std::log(std::abs(p));
        sum += q;
        sq += q * q;
        ++count;
      }
    if (count < len * len * frac)
      return false;
    double avg = sum / count,
           scale = std::sqrt(std::max(0., sq / count - avg * avg));
    if (!(scale > 1e-5))
      return false;
    double mu = 0;
    for (int j = 0; j < len; ++j)
      for (int i = 0; i < len; ++i) {
        auto p = data[j * len + i];
        float value =
            good(p) ? float(std::clamp((std::log(std::abs(p)) - avg) / scale,
                                       -4., 4.))
                    : 0.f;
        z[j * m + i] = value;
        mu += value;
      }
    for (int j = 0; j < len; ++j)
      for (int i = 0; i < len; ++i)
        z[j * m + i] -= float(mu / (len * len));
    return true;
  };
  if (!texture(a, n, u, .8) || !texture(b, side, v, .12))
    return false;
  double aa = 0;
  for (auto q : u)
    aa += std::norm(q);
  int stride = side + 1;
  std::vector<double> sum(stride * stride), sq(sum), count(sum);
  for (int j = 0; j < side; ++j)
    for (int i = 0; i < side; ++i) {
      int k = (j + 1) * stride + i + 1;
      auto add = [&](std::vector<double> &t, double z) {
        t[k] = z + t[k - 1] + t[k - stride] - t[k - stride - 1];
      };
      double f = v[j * m + i].real();
      add(sum, f);
      add(sq, f * f);
      add(count, good(b[j * side + i]));
    }
  using nisar68::pair_detail::transform;
  transform(u, m, false);
  transform(v, m, false);
  for (int j = 0; j < m * m; ++j)
    v[j] *= std::conj(u[j]);
  transform(v, m, true);
  int ix = 0, iy = 0;
  double best = 0, runner = 0;
  for (int j = 0; j <= 2 * r; ++j)
    for (int i = 0; i <= 2 * r; ++i) {
      int k = j * stride + i;
      auto total = [&](const std::vector<double> &t) {
        return t[k + n * stride + n] - t[k + n] - t[k + n * stride] + t[k];
      };
      double mean = total(sum) / (n * n), p = total(sq) - mean * mean * n * n;
      float score =
          p > 1e-6 && total(count) >= .8 * n * n
              ? float(v[j * m + i].real() / (m * m * std::sqrt(aa * p)))
              : -1;
      v[j * m + i] = score;
      if (score > best) {
        best = score;
        ix = i;
        iy = j;
      }
    }
  if (best < std::max(.075, 5. / n) || !ix || ix == 2 * r || !iy || iy == 2 * r)
    return false;
  for (int j = 0; j <= 2 * r; ++j)
    for (int i = 0; i <= 2 * r; ++i)
      if (std::abs(i - ix) > 3 || std::abs(j - iy) > 3)
        runner = std::max(runner, double(v[j * m + i].real()));
  if (runner * 1.06 >= best)
    return false;
  auto refine = [&](int step) {
    int k = iy * m + ix;
    double l = v[k - step].real(), h = v[k + step].real();
    return (l < 0 || h < 0 || best > .999999 || 2 * best <= l + h)
               ? 0.
               : .5 * (h - l) / (2 * best - l - h);
  };
  tie.x = dx + ix - r + refine(1);
  tie.y = dy + iy - r + refine(m);
  tie.peak = best;
  return true;
}
inline QPointF anchorResidual(QPointF residual, QPointF dem, QPointF flat,
                              bool inherited) {
  return inherited ? residual + flat - dem : residual;
}
struct GradientQA {
  double a = 0, b = 0, aa = 0, ab = 0, bb = 0;
  int count = 0;
  void add(double model, double residual) {
    double x = std::remainder(model, 6.283185307179586),
           y = std::remainder(residual, 6.283185307179586);
    if (!std::isfinite(x + y) || std::abs(x) > 2.5 || std::abs(y) > 2.5)
      return;
    ++count;
    a += x;
    b += y;
    aa += x * x;
    bb += y * y;
    ab += x * y;
  }
  QJsonObject report() const {
    QJsonObject q{{"edges", count}};
    double xx = count * aa - a * a, yy = count * bb - b * b,
           xy = count * ab - a * b;
    if (count >= 128 && xx > .0001 * count * count && yy > 0) {
      q["correlation"] = xy / std::sqrt(xx * yy);
      q["residualPerModel"] = xy / xx;
    }
    return q;
  }
};
struct Affine {
  QPointF c, u, v;
  QPointF at(double a, double b) const { return c + a * u + b * v; }
};
inline double error(const Affine &f, const Tie &t) {
  QPointF d = f.at(t.u, t.v) - QPointF(t.x, t.y);
  return std::hypot(d.x(), d.y());
}
inline Affine robustFit(const std::vector<Tie> &t, int &used, double &rms) {
  int n = int(t.size()), best = 0;
  double ss = 1e30;
  Affine out;
  for (int a = 0; a < n; ++a)
    for (int b = 0; b < a; ++b)
      for (int c = 0; c < b; ++c) {
        auto z = [&](int i) { return QPointF(t[i].x, t[i].y); };
        double x = t[b].u - t[a].u, y = t[b].v - t[a].v, X = t[c].u - t[a].u,
               Y = t[c].v - t[a].v;
        double det = x * Y - y * X;
        if (std::abs(det) < .005)
          continue;
        Affine f;
        f.u = ((z(b) - z(a)) * Y - (z(c) - z(a)) * y) / det;
        f.v = ((z(c) - z(a)) * x - (z(b) - z(a)) * X) / det;
        f.c = z(a) - f.at(t[a].u, t[a].v);
        int k = 0;
        double s = 0;
        for (auto &p : t) {
          double e = error(f, p);
          if (e < .8) {
            ++k;
            s += e * e;
          }
        }
        if (k > best || (k == best && s < ss)) {
          out = f;
          ss = s;
          best = k;
        }
      }
  require(best >= 5 && best * 2 > n,
          "ALOS 配准可靠控制点不足，请检查几何、选区、初始偏移与搜索半径");
  double x = 0, y = 0;
  QPointF z;
  used = 0;
  for (auto &p : t)
    if (error(out, p) < .8) {
      x += p.u;
      y += p.v;
      z += QPointF(p.x, p.y);
      ++used;
    }
  x /= used;
  y /= used;
  z /= used;
  double xx = 0, yy = 0, xy = 0;
  QPointF xz, yz;
  for (auto &p : t)
    if (error(out, p) < .8) {
      double a = p.u - x, b = p.v - y;
      auto d = QPointF(p.x, p.y) - z;
      xx += a * a;
      xy += a * b;
      yy += b * b;
      xz += a * d;
      yz += b * d;
    }
  double det = xx * yy - xy * xy;
  require(det > 1e-6, "ALOS 配准控制点分布退化");
  Affine f;
  f.u = (yy * xz - xy * yz) / det;
  f.v = (xx * yz - xy * xz) / det;
  f.c = z - f.at(x, y);
  rms = 0;
  for (auto &p : t)
    if (error(out, p) < .8) {
      double e = error(f, p);
      rms += e * e;
    }
  rms = std::sqrt(rms / used);
  return f;
}
inline C sample(const Data &data, QRect box, QPointF pos) {
  static const auto lut = []() {
    std::array<std::array<float, 8>, 1025> table{};
    for (int i = 0; i <= 1024; ++i) {
      if (!i || i == 1024) {
        table[i][3 + i / 1024] = 1;
        continue;
      }
      double s = 0;
      for (int j = 0; j < 8; ++j) {
        double a = (j - 3 - i / 1024.) * 3.141592653589793;
        s += table[i][j] = float(4 * std::sin(a) * std::sin(a / 4) / (a * a));
      }
      for (float &w : table[i])
        w /= s;
    }
    return table;
  }();
  int x = int(std::floor(pos.x())), y = int(std::floor(pos.y()));
  auto &u = lut[qRound(1024 * (pos.x() - x))];
  auto &v = lut[qRound(1024 * (pos.y() - y))];
  C out{};
  int k = (y - box.y() - 3) * box.width() + x - box.x() - 3;
  for (int j = 0; j < 8; ++j)
    if (v[j] != 0) {
      C r{};
      for (int i = 0; i < 8; ++i)
        if (u[i] != 0) {
          auto z = data[k + j * box.width() + i];
          if (!good(z))
            return {};
          r += u[i] * z;
        }
      out += v[j] * r;
    }
  return out;
}
} // namespace pair690
} // namespace alos
