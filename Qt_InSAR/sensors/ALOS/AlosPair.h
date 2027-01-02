#include "sensors/ALOS/AlosSurface.h"
#include <map>
#pragma once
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
inline QJsonObject pair(QString reference, QString secondary, QRect roi,
                        QString outputDir, std::atomic_bool *cancel = nullptr,
                        std::function<void(int)> progress = {},
                        QPoint seed = QPoint(), int radius = 48,
                        const alosgeo::Model *master = nullptr,
                        const alosgeo::Model *slave = nullptr,
                        double height = 0, QString demPath = {},
                        QString geoid = {}, QJsonObject base = {}) {
  using namespace pair690;
  auto update = [&](int p) {
    if (progress)
      progress(p);
    require(!cancel || !cancel->load(), "ALOS 配准已取消");
  };
  update(0);
  auto a = openSlc(reference), b = openSlc(secondary);
  int w = roi.width(), h = roi.height();
  require(w >= 128 && h >= 128 && qint64(w) * h <= 300000000 &&
              bounds(a.get()).contains(roi),
          "ALOS 选区须在主影像内，边长至少 128 且不超过三亿像元");
  require(radius >= 2 && radius <= 512 && std::abs(double(seed.x())) < 1e7 &&
              std::abs(double(seed.y())) < 1e7,
          "ALOS 搜索半径或初始偏移无效");
  require(bool(master) == bool(slave) && (master || demPath.isEmpty()),
          "ALOS 几何校正需要双景轨道");
  alos698::Surface surface{master, slave};
  bool terrainMode = !demPath.isEmpty();
  if (master) {
    require(QSize(master->width, master->height) == bounds(a.get()).size() &&
                QSize(slave->width, slave->height) == bounds(b.get()).size() &&
                std::abs(master->wavelength - slave->wavelength) < 1e-6 &&
                master->wavelength > .2 &&
                std::abs(master->dr / slave->dr - 1) < .01 &&
                std::abs(master->dt / slave->dt - 1) < .01,
            "ALOS 轨道模型尺寸、波长或采样间隔不匹配");
    if (terrainMode)
      surface.init(demPath, geoid, roi, height);
  }
  int step = demPath.isEmpty() ? 64 : 16;
  int nx = (w - 2) / step + 1, ny = (h - 2) / step + 1;
  std::vector<QPointF> mesh((nx + 1) * (ny + 1));
  std::vector<QPointF> flat(mesh.size()), localOffset(mesh.size());
  std::vector<float> hazard(mesh.size(), NAN);
  if (master)
    for (int j = 0; j <= ny; ++j) {
      update(15 * j / ny);
      for (int i = 0; i <= nx; ++i) {
        double x = roi.x() + i * (w - 1.) / nx, y = roi.y() + j * (h - 1.) / ny;
        int k = j * (nx + 1) + i, code;
        flat[k] = surface.point(x, y, height, false, code);
        double z;
        mesh[k] =
            terrainMode ? surface.point(x, y, height, true, code, &z) : flat[k];
        if (terrainMode && !code) {
          double l, r, t, b, h1, h2;
          if (master->ground(x - 4, y, z, l, t) &&
              master->ground(x + 4, y, z, r, b) &&
              surface.elevation(l, t, h1) && surface.elevation(r, b, h2)) {
            double dist =
                       (alosgeo::xyz(l, t, z) - alosgeo::xyz(r, b, z)).norm(),
                   si = 8 * master->dr / dist;
            if (si > 0 && si < 1) {
              double tangent = si / std::sqrt(1 - si * si),
                     slope = (h2 - h1) / dist;
              hazard[k] = slope >= tangent ? 1 : slope <= -1 / tangent ? 2 : 0;
            }
          }
        }
      }
    }
  auto interpolate = [&](const std::vector<QPointF> &grid, double u, double v) {
    double p = (u + .5) * nx, q = (v + .5) * ny;
    int i = std::min(nx - 1, int(p)), j = std::min(ny - 1, int(q));
    p -= i;
    q -= j;
    const auto *t = grid.data() + j * (nx + 1) + i;
    return (1 - q) * ((1 - p) * t[0] + p * t[1]) +
           q * ((1 - p) * t[nx + 1] + p * t[nx + 2]);
  };
  auto predict = [&](double u, double v) { return interpolate(mesh, u, v); };
  std::vector<Tie> ties;
  int n = std::clamp(std::min(w, h) / 3, 48, 128) & ~1;
  const int cols = w > 4096 ? 7 : 5, rows = h > 8192 ? 11 : h > 4096 ? 7 : 5;
  int used = 0, geometryPoints = 0, attempts = 0;
  double rms = 0;
  Affine fit;
  const int initialRadius = radius;
  if (!base.isEmpty()) {
    auto f = base["residualAffineXY"].toArray();
    require(f.size() == 6 && terrainMode, "缺少基础配准模型");
    fit.c = {f[0].toDouble(), f[1].toDouble()};
    fit.u = {f[2].toDouble(), f[3].toDouble()};
    fit.v = {f[4].toDouble(), f[5].toDouble()};
    for (auto v : base["controls"].toArray()) {
      auto t = v.toArray();
      if (t.size() == 6)
        ties.push_back({t[0].toDouble(), t[1].toDouble(), t[2].toDouble(),
                        t[3].toDouble(), t[4].toDouble()});
    }
    used = base["inliers"].toInt();
    rms = base["fitRmsPx"].toDouble();
    geometryPoints = base["geometryPoints"].toInt();
  } else
    for (;;) {
      ++attempts;
      geometryPoints = 0;
      ties.clear();
      for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i) {
          update((attempts == 1 ? 15 : 28) +
                 (attempts == 1 ? 13 : 12) * (j * cols + i) / (rows * cols));
          // Cell centres avoid zero-padded borders and missing slave overlap.
          int x = n / 2 + int((w - n) * (i + .5) / cols),
              y = n / 2 + int((h - n) * (j + .5) / rows);
          Tie t{x / (w - 1.) - .5, y / (h - 1.) - .5, 0, 0, 0};
          auto d = predict(t.u, t.v);
          if (!std::isfinite(d.x()) || !std::isfinite(d.y()))
            continue;
          ++geometryPoints;
          if (match(a.get(), b.get(), x + roi.x(), y + roi.y(),
                    seed.x() + qRound(d.x()), seed.y() + qRound(d.y()), n,
                    radius, t)) {
            t.x -= d.x();
            t.y -= d.y();
            ties.push_back(t);
          }
        }
      try {
        fit = robustFit(ties, used, rms);
        break;
      } catch (const std::runtime_error &e) {
        if (geometryPoints >= 5 && radius < 192) {
          radius = 192;
          continue;
        }
        auto msg = QString("配准失败，网格 %1 点，几何有效 %2 点，匹配 %3 "
                           "点，搜索半径 %4 像元。")
                       .arg(rows * cols)
                       .arg(geometryPoints)
                       .arg(int(ties.size()))
                       .arg(radius);
        msg +=
            geometryPoints < 5
                ? QString(
                      "请检查双景轨道、DEM 覆盖及高程基准，或先不带 DEM 测试。")
                : QString::fromUtf8(e.what());
        throw std::runtime_error(msg.toUtf8().constData());
      }
    }
  // Residuals measured against the constant surface already include terrain
  // displacement.
  std::vector<Tie> anchors;
  if (terrainMode)
    for (auto t : ties) {
      auto e = anchorResidual(QPointF(t.x, t.y) - fit.at(t.u, t.v),
                              predict(t.u, t.v), interpolate(flat, t.u, t.v),
                              !base.isEmpty());
      if (error(fit, t) < .8 && std::hypot(e.x(), e.y()) < .5) {
        t.x = e.x();
        t.y = e.y();
        anchors.push_back(t);
      }
    }
  auto buildLocal = [&] {
    if (anchors.size() >= 5)
      for (int j = 0; j <= ny; j++)
        for (int i = 0; i <= nx; i++) {
          double weight = 0;
          QPointF sum;
          int count = 0;
          for (auto t : anchors) {
            double dist = std::hypot(t.u + .5 - double(i) / nx,
                                     t.v + .5 - double(j) / ny);
            if (dist >= .34)
              continue;
            double a = (.34 - dist) * (.34 - dist) / (.0025 + dist * dist);
            sum += a * QPointF(t.x, t.y);
            weight += a;
            count++;
          }
          if (count >= 3)
            localOffset[j * (nx + 1) + i] = sum / (weight + 1.);
        }
  };
  buildLocal();
  auto original = localOffset;
  size_t initial = anchors.size();
  int trials = 0, proposed = 0;
  double beforeX = 0, beforeY = 0, afterX = 0, afterY = 0;
  bool accepted = false;
  if (terrainMode && initial >= 5 && w - n >= 4 * cols && h - n >= 4 * rows) {
    // Quarter-cell training and three-quarter selection centres. The integer
    // grid below remains independent of both stages.
    for (int pass = 0; pass < 2; pass++) {
      for (int j = 0; j < rows; j++)
        for (int i = 0; i < cols; i++) {
          require(!cancel || !cancel->load(), "已取消");
          double f = pass ? .75 : .25;
          int x = n / 2 + int((w - n) * (i + f) / cols),
              y = n / 2 + int((h - n) * (j + f) / rows);
          double u = x / (w - 1.) - .5, v = y / (h - 1.) - .5;
          auto old = interpolate(original, u, v);
          if (!pass) {
            int close = 0;
            double err = 0;
            for (size_t k = 0; k < initial; k++) {
              auto a0 = anchors[k];
              if (std::hypot(a0.u - u, a0.v - v) < .19) {
                ++close;
                err += std::hypot(a0.x - old.x(), a0.y - old.y());
              }
            }
            if (close >= 3 && err < .12 * close)
              continue;
          }
          auto pred = predict(u, v) + fit.at(u, v);
          Tie t{u, v, 0, 0, 0};
          if (!std::isfinite(pred.x() + pred.y()) ||
              !match(a.get(), b.get(), x + roi.x(), y + roi.y(),
                     qRound(pred.x() + old.x()), qRound(pred.y() + old.y()), n,
                     6, t) ||
              t.peak < .15)
            continue;
          t.x -= pred.x();
          t.y -= pred.y();
          if (std::hypot(t.x, t.y) > .5)
            continue;
          if (!pass) {
            anchors.push_back(t);
            continue;
          }
          auto now = interpolate(localOffset, u, v);
          ++trials;
          beforeX += std::pow(t.x - old.x(), 2);
          beforeY += std::pow(t.y - old.y(), 2);
          afterX += std::pow(t.x - now.x(), 2);
          afterY += std::pow(t.y - now.y(), 2);
        }
      if (!pass) {
        proposed = int(anchors.size() - initial);
        if (!proposed)
          break;
        buildLocal();
      }
    }
    accepted = trials >= 8 && afterX <= beforeX && afterY <= beforeY &&
               afterX + afterY < .98 * (beforeX + beforeY);
    if (!accepted) {
      anchors.resize(initial);
      localOffset = original;
    }
  }
  // Separate check centres, never fitted back into the warp.
  QJsonArray checks, terrainChecks;
  double x2 = 0, y2 = 0;
  int checked = 0, attempted = 0;
  for (int j = 1; j < rows; ++j)
    for (int i = 1; i < cols; ++i) {
      require(!cancel || !cancel->load(), "已取消");
      int x = n / 2 + (w - n) * i / cols, y = n / 2 + (h - n) * j / rows;
      double u = x / (w - 1.) - .5, v = y / (h - 1.) - .5;
      auto predicted =
          predict(u, v) + fit.at(u, v) + interpolate(localOffset, u, v);
      if (!std::isfinite(predicted.x() + predicted.y()))
        continue;
      Tie t{};
      ++attempted;
      QJsonObject item{{"col", x}, {"row", y}};
      if (match(a.get(), b.get(), x + roi.x(), y + roi.y(),
                qRound(predicted.x()), qRound(predicted.y()), n, 6, t)) {
        double dx = t.x - predicted.x(), dy = t.y - predicted.y();
        item["dx"] = dx;
        item["dy"] = dy;
        item["peak"] = t.peak;
        x2 += dx * dx;
        y2 += dy * dy;
        ++checked;
      }
      checks.append(item);
    }
  QJsonObject validation{
      {"attempted", attempted}, {"matched", checked}, {"windows", checks}};
  if (checked) {
    validation["rangeRmsPx"] = std::sqrt(x2 / checked);
    validation["azimuthRmsPx"] = std::sqrt(y2 / checked);
  }
  validation["adaptive"] =
      QJsonObject{{"newAnchors", proposed},
                  {"accepted", accepted},
                  {"selectionCount", trials},
                  {"beforeSSE", QJsonArray{beforeX, beforeY}},
                  {"afterSSE", QJsonArray{afterX, afterY}}};
  struct PairLag {
    std::complex<double> m{}, s{};
    double a = 0, b = 0, c = 0, d = 0;
    int count = 0;
    void add(C x, C y, C u, C v) {
      m += std::complex<double>(x) * std::conj(std::complex<double>(y));
      s += std::complex<double>(u) * std::conj(std::complex<double>(v));
      a += std::norm(x);
      b += std::norm(y);
      c += std::norm(u);
      d += std::norm(v);
      ++count;
    }
    double rho() const {
      return count >= 1024 && a * b * c * d > 0
                 ? std::min(1., std::abs(m) * std::abs(s) /
                                    std::sqrt(a * b * c * d))
                 : -1.;
    }
  } lagX, lagY;
  QDir dir(outputDir);
  require(!outputDir.isEmpty() && dir.mkpath("."), "ALOS 输出目录创建失败");
  const qint64 outputBytes = qint64((w + 255) / 256) * ((h + 255) / 256) * 256 *
                             256 * (terrainMode ? 36 : 28);
  QStorageInfo store(dir.absolutePath());
  if (store.isValid() && store.isReady() && store.bytesAvailable() >= 0 &&
      store.bytesAvailable() < outputBytes + 16777216)
    throw std::runtime_error(QString("输出空间不足，预计至少 %1 MiB")
                                 .arg(outputBytes / 1048576 + 16)
                                 .toUtf8()
                                 .constData());
  QTemporaryDir tmp(dir.absoluteFilePath(".pair-XXXXXX"));
  require(tmp.isValid(), "ALOS 暂存目录创建失败");
  QStringList names{"wrapped_phase_rad.tif", "coherence.tif",
                    "wrapped_complex.tif",   "flat_phase.tif",
                    "alos_reason.tif",       "raw_phase.tif"};
  if (terrainMode)
    names << "terrain_phase.tif" << "slope_risk.tif";
  const int powerId = names.size();
  names << "master_power.tif" << "secondary_power.tif";
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  require(driver, "缺少 GTiff 驱动");
  std::vector<Dataset> ds;
  for (int i = 0; i < names.size(); ++i) {
    require(!QFile::exists(dir.filePath(names[i])), "ALOS 输出已存在");
    char tiles[] = "TILED=YES";
    char *options[] = {tiles, nullptr};
    ds.emplace_back(driver->Create(tmp.filePath(names[i]).toUtf8(), w, h, 1,
                                   i == 2 ? GDT_CFloat32 : GDT_Float32,
                                   options),
                    GDALClose);
    require(bool(ds.back()), "ALOS 影像创建失败");
    if (i != 2)
      require(ds.back()->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None,
              "ALOS NoData 设置失败");
  }
  std::array<int, 7> reasons{};
  int refined = 0, overlap = 0;
  int valid = 0;
  double cohSum = 0;
  for (int top = 0; top < h; top += 256)
    for (int left = 0; left < w; left += 256) {
      update(40 +
             int(59. * (top + left * std::min(256, h - top) / double(w)) / h));
      QRect core = QRect(left + roi.x(), top + roi.y(), 256, 256) & roi;
      QRect tile = core.adjusted(-3, -3, 3, 3) & roi, box;
      int tw = tile.width(), th = tile.height(),
          count = core.width() * core.height();
      auto ref = pair690::read(a.get(), tile);
      std::vector<QPointF> loc(tw * th);
      std::vector<double> correction(tw * th), flatCorr(tw * th);
      std::vector<float> reason(tw * th, 1), flatBand(count, NAN),
          terrainBand(count, NAN), raw(count, NAN), codes(count),
          risk(count, NAN);

      struct Node {
        QPointF d;
        int code;
      };
      std::map<std::pair<int, int>, Node> finer;
      auto refine = [&](int x, int y, int &code) {
        int l = (x - roi.x()) / 4 * 4 + roi.x(),
            t = (y - roi.y()) / 4 * 4 + roi.y();
        int r = std::min(l + 4, roi.right()), b = std::min(t + 4, roi.bottom());
        QPointF result;
        code = 0;
        for (int xx : {l, r})
          for (int yy : {t, b}) {
            auto key = std::make_pair(xx, yy);
            if (!finer.count(key)) {
              Node node;
              node.d = surface.point(xx, yy, height, true, node.code);
              finer[key] = node;
              ++refined;
            }
            auto node = finer[key];
            if (node.code) {
              code = node.code;
              return QPointF(NAN, NAN);
            }
            result += node.d *
                      ((r == l ? .5 : 1. - std::abs(xx - x) / double(r - l)) *
                       (b == t ? .5 : 1. - std::abs(yy - y) / double(b - t)));
          }
        return result;
      };
      for (int j = 0; j < th; ++j)
        for (int i = 0; i < tw; ++i) {
          int k = j * tw + i, x = i + tile.x(), y = j + tile.y();
          if (!good(ref[k])) {
            ref[k] = {};
            continue;
          }
          double u = (x - roi.x()) / (w - 1.) - .5,
                 v = (y - roi.y()) / (h - 1.) - .5;
          auto d = predict(u, v);
          auto fd = interpolate(flat, u, v);
          int code = 0;
          if (terrainMode && !std::isfinite(d.x()))
            d = refine(x, y, code);
          if (code || !std::isfinite(fd.x()) || !std::isfinite(d.x())) {
            reason[k] = code ? code : 4;
            ref[k] = {};
            continue;
          }
          reason[k] = 5;
          auto s = loc[k] =
              QPointF(x, y) + d + fit.at(u, v) +
              (terrainMode ? interpolate(localOffset, u, v) : QPointF());
          if (master)
            flatCorr[k] = -12.566370614359172 *
                          ((slave->r0 - master->r0) + (x + fd.x()) * slave->dr -
                           x * master->dr) /
                          master->wavelength;

          if (!(s.x() >= 0 && s.y() >= 0 && s.x() < b->GetRasterXSize() &&
                s.y() < b->GetRasterYSize())) {
            ref[k] = {};
            continue;
          }
          reason[k] = 6;
          if (core.contains(x, y))
            ++overlap;
          box |= QRect(int(s.x()) - 3, int(s.y()) - 3, 8, 8);
          // Remove only the range phase predicted by the physical model.
          if (master)
            correction[k] = -12.566370614359172 *
                            ((slave->r0 - master->r0) +
                             (x + d.x()) * slave->dr - x * master->dr) /
                            master->wavelength;
        }
      Data secondaryData = box.isEmpty() ? Data{} : pair690::read(b.get(), box);
      Data registered(tw * th), cross(tw * th), ifg(count);
      std::vector<float> p(tw * th), q(p), phase(count, NAN), coh(phase),
          masterPower(phase), secondaryPower(phase);
      for (int k = 0; k < tw * th; ++k)
        if (good(ref[k])) {
          auto z = sample(secondaryData, box, loc[k]);
          if (!good(z))
            continue;
          auto c = ref[k] * std::conj(z) *
                   std::polar(1.f, float(std::remainder(correction[k],
                                                        6.283185307179586)));
          if (good(c)) {
            registered[k] = z;
            cross[k] = c;
            p[k] = std::norm(ref[k]);
            q[k] = std::norm(z);
          }
        }
      for (int y = core.top(); y <= core.bottom(); ++y)
        for (int x = core.left(); x <= core.right(); ++x) {
          int k = (y - tile.y()) * tw + x - tile.x();
          if (!good(cross[k]))
            continue;
          if (x % 8 == 3 && y % 8 == 3) {
            if (k % tw && good(cross[k - 1]))
              lagX.add(ref[k], ref[k - 1], registered[k], registered[k - 1]);
            if (k >= tw && good(cross[k - tw]))
              lagY.add(ref[k], ref[k - tw], registered[k], registered[k - tw]);
          }
          std::complex<double> sum{};
          double aa = 0, bb = 0;
          int support = 0;
          for (int j = std::max(tile.top(), y - 3);
               j <= std::min(tile.bottom(), y + 3); ++j)
            for (int i = std::max(tile.left(), x - 3);
                 i <= std::min(tile.right(), x + 3); ++i) {
              int l = (j - tile.top()) * tw + i - tile.left();
              sum += cross[l];
              aa += p[l];
              bb += q[l];
              support += cross[l] != C{};
            }
          if (support < 24 || !(aa * bb > 0 && std::isfinite(aa * bb)))
            continue;
          int idx = (y - core.y()) * core.width() + x - core.x();
          reason[k] = 0;
          flatBand[idx] =
              float(std::remainder(-flatCorr[k], 6.283185307179586));
          raw[idx] = float(std::remainder(std::arg(cross[k]) - correction[k],
                                          6.283185307179586));
          if (terrainMode) {
            terrainBand[idx] = float(
                std::remainder(flatCorr[k] - correction[k], 6.283185307179586));
            risk[idx] =
                hazard[qRound((y - roi.y()) * double(ny) / (h - 1)) * (nx + 1) +
                       qRound((x - roi.x()) * double(nx) / (w - 1))];
          }
          masterPower[idx] = p[k];
          secondaryPower[idx] = q[k];
          ifg[idx] = cross[k];
          phase[idx] = std::arg(cross[k]);
          coh[idx] = float(std::min(1., std::abs(sum) / std::sqrt(aa * bb)));
          cohSum += coh[idx];
          ++valid;
        }
      if (terrainMode) {
        GradientQA gx, gy;
        for (int j = 0; j < count; j++) {
          if (!(coh[j] >= .4) || risk[j] != 0)
            continue;
          auto sampleEdge = [&](int k, GradientQA &g) {
            if (coh[k] >= .4 && risk[k] == 0)
              g.add(terrainBand[j] - terrainBand[k], phase[j] - phase[k]);
          };
          if (j % core.width())
            sampleEdge(j - 1, gx);
          if (j >= core.width())
            sampleEdge(j - core.width(), gy);
        }
        terrainChecks.append(QJsonObject{{"x", left},
                                         {"y", top},
                                         {"range", gx.report()},
                                         {"azimuth", gy.report()}});
      }
      auto save = [&](int id, void *buf) {
        require(ds[id]->GetRasterBand(1)->RasterIO(
                    GF_Write, left, top, core.width(), core.height(), buf,
                    core.width(), core.height(),
                    id == 2 ? GDT_CFloat32 : GDT_Float32, 0, 0) == CE_None,
                "ALOS 干涉图写入失败");
      };
      save(0, phase.data());
      save(1, coh.data());
      save(2, ifg.data());
      save(powerId, masterPower.data());
      save(powerId + 1, secondaryPower.data());
      for (int j = 0; j < core.height(); ++j)
        for (int i = 0; i < core.width(); ++i) {
          int flag = int(
              reason[(j + core.y() - tile.y()) * tw + i + core.x() - tile.x()]);
          codes[j * core.width() + i] = flag;
          ++reasons[flag];
        }
      save(3, flatBand.data());
      save(4, codes.data());
      save(5, raw.data());
      if (terrainMode) {
        save(6, terrainBand.data());
        save(7, risk.data());
      }
    }
  require(valid > 0, "ALOS 配准后没有有效像元");
  for (auto &d : ds)
    require(d->GetRasterBand(1)->FlushCache() == CE_None, "ALOS 栅格刷新失败");
  ds.clear();
  update(99);
  for (int i = 0; i < names.size(); ++i)
    if (!QFile::rename(tmp.filePath(names[i]), dir.filePath(names[i]))) {
      for (int j = 0; j < i; ++j)
        QFile::remove(dir.filePath(names[j]));
      require(false, "ALOS 产品保存失败");
    }
  if (progress)
    progress(100);
  auto d = fit.c + predict(0, 0) + interpolate(localOffset, 0, 0);
  int flagged = 0, measured = 0;
  for (auto v : terrainChecks) {
    auto q = v.toObject();
    bool valid = false, high = false;
    for (auto axis : {"range", "azimuth"}) {
      auto item = q[axis].toObject();
      if (!item.contains("correlation"))
        continue;
      valid = true;
      high |= std::abs(item["correlation"].toDouble()) >= .35;
    }
    measured += valid;
    flagged += high;
  }
  QJsonArray controls;
  for (auto t : ties)
    controls.append(QJsonArray{t.u, t.v, t.x, t.y, t.peak, error(fit, t)});
  return {
      {"phase", dir.absoluteFilePath(names[0])},
      {"coherence", dir.absoluteFilePath(names[1])},
      {"complex", dir.absoluteFilePath(names[2])},
      {"powerFiles", QJsonArray{names[powerId], names[powerId + 1]}},
      {"width", w},
      {"height", h},
      {"offsetX", d.x()},
      {"offsetY", d.y()},
      {"validPixels", double(valid)},
      {"overlapPixels", overlap},
      {"registrationCheck", validation},
      {"slcCorrelation", QJsonArray{lagX.rho(), lagY.rho()}},
      {"lagSamples", QJsonArray{lagX.count, lagY.count}},
      {"datumWarning", surface.warning},
      {"terrainGradientChecks", terrainChecks},
      {"terrainEvaluated", measured},
      {"terrainCorrelationFlags", flagged},
      {"baseFitReused", !base.isEmpty()},
      {"reasonCounts",
       QJsonArray{reasons[0], reasons[1], reasons[2], reasons[3], reasons[4],
                  reasons[5], reasons[6]}},
      {"reasonLabels",
       "valid,master,DEM/geoid missing,nonconvergence,geometry,outside "
       "slave,resampling/support"},
      {"preflightFraction", terrainMode ? QJsonValue(surface.samples / 289.)
                                        : QJsonValue(QJsonValue::Null)},
      {"initialDEM", terrainMode ? QJsonValue(surface.initial)
                                 : QJsonValue(QJsonValue::Null)},
      {"datum", surface.datum},
      {"geoid", geoid},
      {"localAnchors", int(anchors.size())},
      {"roots", surface.success},
      {"bracketRoots", surface.bracket},
      {"rootFailures", surface.failed},
      {"refinedNodes", refined},
      {"validFraction", double(valid) / (w * h)},
      {"ties", int(ties.size())},
      {"searchRadius", radius},
      {"initialRadius", initialRadius},
      {"attempts", attempts},
      {"fullScene", roi == bounds(a.get())},
      {"controlGrid", QJsonArray{cols, rows}},
      {"geometryPoints", geometryPoints},
      {"tileSize", 256},
      {"halo", 3},
      {"seed", QJsonArray{seed.x(), seed.y()}},
      {"controls", controls},
      {"controlFields",
       "normalizedCol,normalizedRow,residualDx,residualDy,peakNCC,errorPx"},
      {"residualAffineXY", QJsonArray{fit.c.x(), fit.c.y(), fit.u.x(),
                                      fit.u.y(), fit.v.x(), fit.v.y()}},
      {"inliers", used},
      {"fitRmsPx", rms},
      {"meanCoherence", cohSum / valid},
      {"radarWindow", QJsonArray{roi.x(), roi.y(), w, h}},
      {"method", "log-amplitude NCC, robust affine, Lanczos4, 7x7 coherence"},
      {"phaseReference", !master             ? "raw"
                         : demPath.isEmpty() ? "constant ellipsoid height"
                                             : "ellipsoidal DEM"},
      {"heightM", height},
      {"dem", demPath},
      {"meshStepPx", step},
      {"convention", "reference * conj(secondary)"}};
}
} // namespace alos
