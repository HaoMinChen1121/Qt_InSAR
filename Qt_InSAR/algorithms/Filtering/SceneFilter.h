#pragma once
#include "algorithms/Filtering/GoldsteinFilter.h"
#include "algorithms/Unwrapping/SceneUnwrap.h"
namespace sceneFilter {
using namespace sceneUnwrap::mosaic;
using Z = std::complex<float>;
struct Input {
  std::vector<Z> raw;
  std::vector<float> coherence, validity;
};
template <class T>
std::vector<T> read(GDALRasterBand *b, QRect r, GDALDataType type, T invalid) {
  std::vector<T> a(r.width() * r.height());
  auto load = [&](GDALRasterBand *band, void *data, GDALDataType t) {
    ensure(band &&
               band->RasterIO(GF_Read, r.x(), r.y(), r.width(), r.height(),
                              data, r.width(), r.height(), t, 0, 0) == CE_None,
           "读取滤波窗口失败");
  };
  load(b, a.data(), type);
  if (!(b->GetMaskFlags() & GMF_ALL_VALID)) {
    std::vector<unsigned char> m(a.size());
    load(b->GetMaskBand(), m.data(), GDT_Byte);
    for (size_t i = 0; i < a.size(); ++i)
      if (!m[i])
        a[i] = invalid;
  }
  return a;
}
struct Stats {
  QJsonObject quality, scope;
};
template <class Reader, class Tick>
Stats run(QSize size, double alpha, int patch, bool preserve, double threshold,
          QString phaseFile, QString cohFile, QString complexFile,
          Reader reader, Tick tick, int side = 1024, bool adaptive = false,
          bool multi = true) {
  const QRect bounds(QPoint(), size);
  ensure(patch >= 4 && patch <= 256 && !(patch & (patch - 1)) &&
             side >= patch && side % patch == 0 && size.width() >= patch &&
             size.height() >= patch &&
             qint64(size.width()) * size.height() <= 1000000000,
         "滤波范围或窗口无效");
  auto dst = create(phaseFile, size, GDT_Float32);
  DS co(nullptr, GDALClose), cx(nullptr, GDALClose);
  if (!cohFile.isEmpty())
    co = create(cohFile, size, GDT_Float32);
  if (!complexFile.isEmpty())
    cx = create(complexFile, size, GDT_CFloat32);
  DS scale(nullptr, GDALClose);
  if (multi && adaptive && alpha > 0 && patch >= 16)
    scale = create(QFileInfo(phaseFile).dir().filePath("fine_weight.tif"), size,
                   GDT_Float32);
  double fineSum = 0;
  int proposals = 0, rollback = 0;
  auto cfg = compute::policy();
  int threads = cfg.budget(cfg.filter), cudaTiles = 0;
  QLibrary cuda;
  using Angles = int (*)(const void *, float *, int);
  Angles angles = nullptr;
  if (cfg.gpu) {
    cuda.setFileName(QCoreApplication::applicationDirPath() + "/QsarCuda.dll");
    angles = reinterpret_cast<Angles>(cuda.resolve("qsarAngles"));
    if (!angles)
      qWarning() << "CUDA unavailable; CPU fallback" << cuda.errorString();
  }
  int count = 0, total = ((size.width() + side - 1) / side) *
                         ((size.height() + side - 1) / side);
  int pixels = 0, sCells = 0, sBefore = 0, sAfter = 0;
  int common = 0, rawCount = 0, before = 0, after = 0, cells = 0;
  qint64 edges = 0;
  double change = 0, grad0 = 0, grad1 = 0;
  auto wrap = [](double a) { return std::remainder(a, tau); };
  for (int y = 0; y < size.height(); y += side)
    for (int x = 0; x < size.width(); x += side) {
      tick(100 * count / total);
      // Keep FFT origins on the global half-patch lattice. Only the core owns
      // output cells.
      QRect core = QRect(x, y, side, side).intersected(bounds);
      QRect r = core.adjusted(-patch, -patch, patch, patch).intersected(bounds);
      int w = r.width(), h = r.height();
      auto d = reader(r, core);
      auto &raw = d.raw;
      ensure(int(raw.size()) == w * h && d.coherence.size() == raw.size() &&
                 (d.validity.empty() || d.validity.size() == raw.size()),
             "滤波输入尺寸不一致");
      auto filtered = sar::goldsteinFilter(
          raw.data(), w, h, alpha, patch, adaptive ? 3 : 5, 4096,
          [&](int p) { tick((100 * count + (scale ? p / 2 : p)) / total); },
          preserve, adaptive ? d.coherence.data() : nullptr);
      ensure(filtered.size() == raw.size(), "Goldstein 失败，请检查 FFTW");
      std::vector<float> weight;
      if (scale) {
        weight.assign(w * h, -9999.f);
        auto fine = sar::goldsteinFilter(
            raw.data(), w, h, alpha, patch / 2, 3, 4096,
            [&](int p) { tick((100 * count + 50 + p / 2) / total); }, preserve,
            d.coherence.data());
        ensure(fine.size() == raw.size(), "细尺度滤波失败");
        for (int i = w * h - 1; i >= 0; --i) {
          if (raw[i] == Z{})
            continue;
          weight[i] = 0;
          if (i < w || i % w == 0 || raw[i - 1] == Z{} || raw[i - w] == Z{} ||
              std::abs(fine[i]) <= 0 || std::abs(filtered[i]) <= 0)
            continue;
          auto coarse = filtered[i] / std::abs(filtered[i]),
               fineUnit = fine[i] / std::abs(fine[i]);
          if ((fineUnit * std::conj(coarse)).real() < .55f)
            continue;
          auto delta = [&](Z a) {
            float m = std::abs(a);
            return m > 0 ? std::abs(coarse - a / m) : 0.f;
          };
          float slope =
              std::max(delta(filtered[i - 1]), delta(filtered[i - w]));
          float mix = .65f * std::clamp((slope - .18f) * 1.5f, 0.f, 1.f) *
                      std::clamp((d.coherence[i] - .3f) * 3.f, 0.f, 1.f);
          if (mix <= 0 || i >= w * (h - 1) || i % w == w - 1)
            continue;
          bool owned = core.contains(r.x() + i % w, r.y() + i / w);
          proposals += owned;
          // Evaluate local curvature on both axes. Do not introduce a branch
          // crossing on any incident edge, hence preserve all 2x2 windings.
          Z next = (1.f - mix) * coarse + mix * fineUnit;
          next /= std::abs(next);
          Z centre{};
          bool safe = true;
          for (int k : {1, w}) {
            Z a = filtered[i - k], b = filtered[i + k];
            if (std::abs(a) <= 0 || std::abs(b) <= 0) {
              safe = false;
              break;
            }
            a /= std::abs(a);
            b /= std::abs(b);
            centre += a + b;
            for (Z neighbor : {a, b}) {
              auto oldDiff = coarse * std::conj(neighbor),
                   newDiff = next * std::conj(neighbor);
              if (oldDiff.real() < -.5f && newDiff.real() < -.5f &&
                  oldDiff.imag() * newDiff.imag() <= 0)
                safe = false;
            }
          }
          if (!safe || ((next - coarse) * std::conj(centre)).real() <= 0) {
            rollback += owned;
            continue;
          }
          weight[i] = mix;
          filtered[i] = next;
        }
      }
      std::vector<float> phase(w * h, -9999);
      std::vector<float> original(w * h);
      bool accelerated = angles && angles(raw.data(), original.data(), w * h) &&
                         angles(filtered.data(), phase.data(), w * h);
      if (accelerated)
        ++cudaTiles;
      else if (angles) {
        angles = nullptr;
        qWarning() << "CUDA failed; CPU fallback";
      }
      compute::ranges(w * h, threads, [&](int begin, int end) {
        for (int i = begin; i < end; ++i) {
          if (!accelerated)
            original[i] = std::arg(raw[i]);
          if (raw[i] == Z{} || !std::isfinite(std::norm(filtered[i])))
            filtered[i] = {};
          if (filtered[i] != Z{}) {
            if (!accelerated)
              phase[i] = std::arg(filtered[i]);
          } else {
            phase[i] = -9999;
            if (co)
              d.coherence[i] = -9999;
          }
        }
      });
      auto okPixel = [&](int i) { return phase[i] != -9999; };
      auto scoped = [&](int i) {
        float c = d.coherence[i];
        return okPixel(i) && c > 0 && c <= 1 && c >= threshold &&
               (d.validity.empty() || d.validity[i] == 1);
      };
      for (int j = y; j <= core.bottom(); ++j)
        for (int k = x; k <= core.right(); ++k) {
          int i = (j - r.y()) * w + k - r.x();
          pixels += scoped(i);
          rawCount += raw[i] != Z{};
          if (!okPixel(i))
            continue;
          ++common;
          double d = wrap(double(phase[i]) - original[i]);
          change += d * d;
          if (i % w == 0 || i < w || !okPixel(i - 1) || !okPixel(i - w) ||
              !okPixel(i - w - 1))
            continue;
          ++cells;
          int ring[] = {i, i - 1, i - w - 1, i - w, i};
          double a = 0, b = 0;
          for (int j = 0; j < 4; ++j) {
            int u = ring[j], v = ring[j + 1];
            double r = wrap(double(original[u]) - original[v]);
            double f = wrap(double(phase[u]) - phase[v]);
            a += r;
            b += f;
            grad0 += r * r;
            grad1 += f * f;
            ++edges;
          }
          if (scoped(i) && scoped(i - 1) && scoped(i - w) &&
              scoped(i - w - 1)) {
            ++sCells;
            sBefore += std::abs(a) > tau / 2;
            sAfter += std::abs(b) > tau / 2;
          }
          before += std::abs(a) > 3.141592653589793;
          after += std::abs(b) > 3.141592653589793;
        }

      auto write = [&](DS &ds, auto &v, GDALDataType t) {
        auto ptr = v.data() + (y - r.y()) * w + x - r.x();
        ensure(ds->GetRasterBand(1)->RasterIO(GF_Write, x, y, core.width(),
                                              core.height(), ptr, core.width(),
                                              core.height(), t, sizeof(*ptr),
                                              w * sizeof(*ptr)) == CE_None,
               "滤波结果写入失败");
      };
      if (scale) {
        write(scale, weight, GDT_Float32);
        for (int j = y - r.y(); j < y - r.y() + core.height(); ++j)
          for (int i = x - r.x(); i < x - r.x() + core.width(); ++i)
            fineSum += std::max(0.f, weight[j * w + i]);
      }
      write(dst, phase, GDT_Float32);
      if (co)
        write(co, d.coherence, GDT_Float32);
      if (cx)
        write(cx, filtered, GDT_CFloat32);
      ++count;
    }
  ensure(common > 0, "滤波区域没有有效相位");
  finish(dst);
  if (co)
    finish(co);
  if (cx)
    finish(cx);
  tick(100);
  QJsonObject qa{{"inputNonzero", rawCount},
                 {"commonPixels", common},
                 {"commonCells", cells}};

  if (scale) {
    finish(scale);
    qa["fineProposed"] = proposals;
    qa["fineRejected"] = rollback;
    qa["fineWindow"] = patch / 2;
    qa["meanFineWeight"] = fineSum / common;
  }
  if (common)
    qa["wrappedChangeRmseRad"] = std::sqrt(change / common);
  if (edges) {
    qa["residuesBefore"] = before;
    qa["residuesAfter"] = after;
    qa["cellEdgeRmsBeforeRad"] = std::sqrt(grad0 / edges);
    qa["cellEdgeRmsAfterRad"] = std::sqrt(grad1 / edges);
    if (before)
      qa["residueReductionPercent"] = 100. * (before - after) / before;
  }
  qa["filterTiles"] = count;
  qa["cudaPhaseTiles"] = cudaTiles;
  qa["phaseThreads"] = threads;
  qa["halo"] = patch;
  return {qa,
          {{"threshold", threshold},
           {"pixels", pixels},
           {"cells", sCells},
           {"residues", sAfter},
           {"residuesBefore", sBefore},
           {"stage", "before water mask"}}};
}
} // namespace sceneFilter
