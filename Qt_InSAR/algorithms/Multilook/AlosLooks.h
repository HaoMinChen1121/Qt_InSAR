#pragma once
#include "sensors/ALOS/AlosPair.h"
namespace alos {
inline void looks(QDir dir, int rx, int ay, std::atomic_bool &stop,
                  QString source = {}, QString coherence = {},
                  QJsonObject *qa = nullptr, bool usePower = false,
                  QString masterIq = {}, QPoint origin = {},
                  bool mountain = false, double threshold = .3) {
  using namespace pair690;
  require(rx >= 1 && rx <= 32 && ay >= 1 && ay <= 32, "多视参数无效");
  auto src =
      openSlc(source.isEmpty() ? dir.filePath("wrapped_complex.tif") : source);
  int w = src->GetRasterXSize(), h = src->GetRasterYSize(), nx = w / rx,
      ny = h / ay;
  require(nx > 0 && ny > 0, "多视后尺寸无效");
  Dataset co(nullptr, GDALClose), out(nullptr, GDALClose);
  if (!coherence.isEmpty()) {
    co.reset(
        static_cast<GDALDataset *>(GDALOpen(coherence.toUtf8(), GA_ReadOnly)));
    require(co && co->GetRasterCount() == 1 && co->GetRasterXSize() == w &&
                co->GetRasterYSize() == h,
            "相干性与复数干涉图不匹配");
    out.reset(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
        dir.filePath("ml_coherence.tif").toUtf8(), nx, ny, 1, GDT_Float32,
        nullptr));
    require(out && out->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None,
            "创建多视相干性失败");
  }
  // Retain the sufficient statistics, not the mean of normalized magnitudes.
  struct Cell {
    std::complex<double> z{};
    double a = 0, b = 0;
    int count = 0;
  };
  Dataset master(nullptr, GDALClose), secondary(nullptr, GDALClose);
  std::vector<float> ma, mb;
  std::vector<Cell> ring;
  if (usePower) {
    require(bool(co), "归一化相干性需要输入掩膜");
    auto load = [&](Dataset &ds, QString name) {
      ds.reset(static_cast<GDALDataset *>(GDALOpen(
          QFileInfo(source).dir().filePath(name).toUtf8(), GA_ReadOnly)));
      require(ds && ds->GetRasterCount() == 1 && ds->GetRasterXSize() == w &&
                  ds->GetRasterYSize() == h &&
                  ds->GetRasterBand(1)->GetRasterDataType() == GDT_Float32,
              "功率栅格缺失或不匹配");
    };
    if (!masterIq.isEmpty()) {
      master = openSlc(masterIq);
      require(bounds(master.get()).contains(QRect(origin, QSize(w, h))),
              "主景范围与干涉图不匹配");
    } else {
      load(master, "master_power.tif");
      load(secondary, "secondary_power.tif");
    }
    ma.resize(w * ay);
    mb.resize(w * ay);
    ring.resize(nx * 5);
  }
  std::vector<float> quality(nx), values(w * ay);
  Dataset dst(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
                  dir.filePath("ml_phase.tif").toUtf8(), nx, ny, 1, GDT_Float32,
                  nullptr),
              GDALClose);
  require(dst && dst->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None,
          "无法创建多视相位");
  std::vector<float> line(nx);
  qint64 weak = 0, cancelled = 0, kept = 0;
  double coherenceSum = 0;
  Dataset baseline(nullptr, GDALClose);
  std::vector<float> uncorrected(nx);
  int accepted = 0, crossings = 0, oneAxis = 0, axisCross = 0;
  if (mountain && usePower) {
    baseline.reset(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
        dir.filePath("coherence_raw.tif").toUtf8(), nx, ny, 1, GDT_Float32,
        nullptr));
    require(baseline &&
                baseline->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None,
            "创建原相干性失败");
  }
  auto writePowerRow = [&](int y) {
    for (int x = 0; x < nx; ++x) {
      uncorrected[x] = quality[x] = NAN;
      if (!ring[(y % 5) * nx + x].count)
        continue;
      Cell sum;
      int cells = 0;
      for (int yy = std::max(0, y - 1); yy <= std::min(ny - 1, y + 1); ++yy)
        for (int xx = std::max(0, x - 1); xx <= std::min(nx - 1, x + 1); ++xx) {
          const auto &v = ring[(yy % 5) * nx + xx];
          sum.z += v.z;
          sum.a += v.a;
          sum.b += v.b;
          sum.count += v.count;
          ++cells;
        }
      if (sum.count < 2 || 2 * sum.count < cells * rx * ay ||
          !(sum.a * sum.b > 0))
        continue;
      quality[x] =
          float(std::min(1., std::abs(sum.z) / std::sqrt(sum.a * sum.b)));
      uncorrected[x] = quality[x];
      // Fit slopes only to the outer perimeter, independently of the central
      // 3x3.
      if (baseline && x >= 2 && x + 2 < nx && y >= 2 && y + 2 < ny &&
          quality[x] >= .15f && quality[x] < .80f) {
        auto z = [&](int i, int j) {
          return ring[((y + j) % 5) * nx + x + i].z;
        };
        using C = std::complex<double>;
        C sx{}, sy{};
        auto unit = [](C a) {
          double m = std::abs(a);
          return m > 0 ? a / m : C{};
        };
        for (int b : {-2, 2})
          for (int a = -2; a < 2; ++a) {
            sx += unit(z(a + 1, b) * std::conj(z(a, b)));
            sy += unit(z(b, a + 1) * std::conj(z(b, a)));
          }
        // For single-axis compensation require agreement on opposite sides.
        bool both = std::min(std::abs(sx), std::abs(sy)) >= 5.6;
        if (!both) {
          bool horizontal = std::abs(sx) > std::abs(sy);
          C first{}, last{};
          for (int i = -2; i < 2; ++i) {
            auto edge = [&](int j) {
              return horizontal ? unit(z(i + 1, j) * std::conj(z(i, j)))
                                : unit(z(j, i + 1) * std::conj(z(j, i)));
            };
            first += edge(-2);
            last += edge(2);
          }
          if (std::min(std::abs(first), std::abs(last)) >= 3.0 &&
              std::abs(std::arg(first * std::conj(last))) < .45) {
            if (horizontal)
              sy = C(1);
            else
              sx = C(1);
          } else
            sx = sy = C(1);
        }
        if (std::hypot(std::arg(sx), std::arg(sy)) > .18) {
          C u = unit(sx), v = unit(sy), flat{};
          for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
              flat += z(i, j) *
                      (i < 0   ? u
                       : i > 0 ? std::conj(u)
                               : C(1)) *
                      (j < 0   ? v
                       : j > 0 ? std::conj(v)
                               : C(1));
          double corrected = std::abs(flat) / std::sqrt(sum.a * sum.b);
          if (corrected > quality[x] + .02) {
            quality[x] = float(
                std::min(corrected, double(quality[x]) + (both ? .12 : .06)));
            if (!both) {
              ++oneAxis;
              axisCross +=
                  uncorrected[x] < threshold && quality[x] >= threshold;
            }
            ++accepted;
            crossings += uncorrected[x] < threshold && quality[x] >= threshold;
          }
        }
      }
      ++kept;
      coherenceSum += quality[x];
    }
    if (baseline)
      require(baseline->GetRasterBand(1)->RasterIO(
                  GF_Write, 0, y, nx, 1, uncorrected.data(), nx, 1, GDT_Float32,
                  0, 0) == CE_None,
              "原相干性写入失败");
    require(out->GetRasterBand(1)->RasterIO(GF_Write, 0, y, nx, 1,
                                            quality.data(), nx, 1, GDT_Float32,
                                            0, 0) == CE_None,
            "写入归一化相干性失败");
  };
  for (int j = 0; j < ny; j++) {
    require(!stop, "已取消");
    auto block = read(src.get(), QRect(0, j * ay, w, ay));
    if (usePower && !masterIq.isEmpty()) {
      auto ref =
          read(master.get(), QRect(origin.x(), origin.y() + j * ay, w, ay));
      for (int k = 0; k < w * ay; ++k) {
        ma[k] = std::norm(ref[k]);
        mb[k] = ma[k] > 0
                    ? float(std::norm(std::complex<double>(block[k])) / ma[k])
                    : 0;
      }
    } else if (usePower) {
      auto readPower = [&](Dataset &ds, std::vector<float> &dst) {
        require(ds->GetRasterBand(1)->RasterIO(GF_Read, 0, j * ay, w, ay,
                                               dst.data(), w, ay, GDT_Float32,
                                               0, 0) == CE_None,
                "读取功率失败");
      };
      readPower(master, ma);
      readPower(secondary, mb);
    }
    require(!stop, "已取消");

    if (co)
      require(co->GetRasterBand(1)->RasterIO(GF_Read, 0, j * ay, w, ay,
                                             values.data(), w, ay, GDT_Float32,
                                             0, 0) == CE_None,
              "读取相干性失败");
    for (int i = 0; i < nx; i++) {
      std::complex<double> sum{};
      int support = 0;
      double mean = 0, aa = 0, bb = 0;
      for (int y = 0; y < ay; y++)
        for (int x = 0; x < rx; x++) {
          auto c = block[y * w + i * rx + x];
          float v = values[y * w + i * rx + x];
          if (good(c) && (!co || (v >= 0 && v <= 1))) {
            if (usePower) {
              int k = y * w + i * rx + x;
              if (!(ma[k] > 0 && mb[k] > 0 && std::isfinite(ma[k]) &&
                    std::isfinite(mb[k])))
                require(false, "有效干涉样本缺少功率，请重建干涉图");
              double product = double(ma[k]) * mb[k];
              require(std::abs(product - std::norm(std::complex<double>(c))) <=
                          .001 * product,
                      "双景功率与复数干涉图不一致，请重建干涉图");
              aa += ma[k];
              bb += mb[k];
            }
            sum += std::complex<double>(c);
            mean += v;
            ++support;
          }
        }
      bool reliable = std::abs(sum) > 0 && (!co || 2 * support >= rx * ay);
      if (usePower)
        ring[(j % 5) * nx + i] = reliable ? Cell{sum, aa, bb, support} : Cell{};
      if (reliable && !usePower) {
        ++kept;
        coherenceSum += mean / support;
      } else if (!reliable && 2 * support < rx * ay) {
        ++weak;
      } else if (!reliable) {
        ++cancelled;
      }
      quality[i] = reliable ? float(mean / support) : NAN;
      line[i] = reliable ? float(std::arg(sum)) : NAN;
    }
    if (usePower && j >= 2)
      writePowerRow(j - 2);
    if (out && !usePower)
      require(out->GetRasterBand(1)->RasterIO(GF_Write, 0, j, nx, 1,
                                              quality.data(), nx, 1,
                                              GDT_Float32, 0, 0) == CE_None,
              "写入多视相干性失败");
    require(dst->GetRasterBand(1)->RasterIO(GF_Write, 0, j, nx, 1, line.data(),
                                            nx, 1, GDT_Float32, 0,
                                            0) == CE_None,
            "多视输出失败");
  }
  if (usePower)
    for (int y = std::max(0, ny - 2); y < ny; ++y)
      writePowerRow(y);
  if (qa && co) {
    *qa = QJsonObject{{"insufficientSupport", double(weak)},
                      {"zeroComplexSum", double(cancelled)},
                      {"validPixels", double(kept)},
                      {"discardedBottomRows", h % ay},
                      {"discardedRightColumns", w % rx}};
    if (baseline) {
      (*qa)["oneAxisCorrected"] = oneAxis;
      (*qa)["oneAxisCrossings"] = axisCross;
      (*qa)["slopeCorrected"] = accepted;
      (*qa)["thresholdCrossings"] = crossings;
      (*qa)["crossingThreshold"] = threshold;
      (*qa)["maxGain"] = .12;
      (*qa)["oneAxisMaxGain"] = .06;
    }
    if (kept)
      (*qa)["meanCoherence"] = coherenceSum / kept;
  }
}
} // namespace alos
