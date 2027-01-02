#pragma once
#include "../../../InSAR_Unwrap/Experiment.h"
#include "products/Provenance.h"
#include "algorithms/Filtering/GoldsteinFilter.h"
#include "algorithms/Filtering/SceneFilter.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gdal_priv.h>
#include <memory>
#include <stdexcept>

namespace alosproc {
inline bool difficult(int pixels, int cells, int residues) {
  if (cells < 2048 || pixels < cells)
    return false;
  double d = double(residues) / cells;
  return d >= .009 || (d >= .005 && cells < .85 * pixels);
}
inline bool reviewedHard(double score, int pixels, int cells, int residues) {
  return difficult(pixels, cells, residues) ||
         (cells >= 2048 &&
          (score >= 1500000. || (pixels >= 600000 && residues >= 1000)));
}
namespace detail {
inline void ensure(bool valid, const char *msg) {
  if (!valid)
    throw std::runtime_error(msg);
}
using Raster = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
inline Raster openRadar(const QString &path) {
  Raster d(static_cast<GDALDataset *>(GDALOpen(path.toUtf8(), GA_ReadOnly)),
           GDALClose);
  double gt[6];
  ensure(d && d->GetRasterCount() == 1 &&
             d->GetRasterBand(1)->GetRasterDataType() == GDT_Float32 &&
             !d->GetSpatialRef() && d->GetGeoTransform(gt) != CE_None,
         "需要雷达坐标单波段 Float32 产品");
  return d;
}
inline void publish(QString a, QString b, QString toA, QString toB) {
  ensure(QFile::rename(a, toA), "无法保存相位，请检查输出目录和同名文件");
  if (!QFile::rename(b, toB)) {
    QFile::remove(toA);
    throw std::runtime_error("无法保存辅助波段，请检查输出目录和同名文件");
  }
}
inline QString stagePath(QString dir) {
  ensure(!dir.isEmpty() && QDir().mkpath(dir), "无法创建输出目录");
  return QDir(sceneJobs::cacheRoot()).filePath("filter_XXXXXX");
}
} // namespace detail

inline QJsonObject filter(QString phase, QString coherence, QString outDir,
                          double alpha, int patch, std::atomic_bool &cancel,
                          std::function<void(int)> progress,
                          bool adaptive = false,
                          double diagnosticThreshold = .3, bool multi = true) {
  using detail::ensure;
  auto tick = [&](int n) {
    if (progress)
      progress(n);
    ensure(!cancel.load(), "已取消");
  };
  tick(0);
  GDALAllRegister();
  auto p = detail::openRadar(phase), c = detail::openRadar(coherence);
  int w = p->GetRasterXSize(), h = p->GetRasterYSize();
  ensure(w == c->GetRasterXSize() && h == c->GetRasterYSize(),
         "相位与相干性尺寸不一致");
  ensure(alpha >= 0 && alpha <= 1 && patch >= 4 && patch <= 256 &&
             !(patch & (patch - 1)) && patch <= w && patch <= h,
         "Goldstein 参数无效");
  QTemporaryDir temp(detail::stagePath(outDir));
  ensure(temp.isValid(), "无法创建滤波工作目录");
  QString a = "filtered_phase.tif", b = "coherence.tif";
  auto stats = sceneFilter::run(
      {w, h}, alpha, patch, false, diagnosticThreshold, temp.filePath(a),
      temp.filePath(b), {},
      [&](QRect r, QRect) {
        sceneFilter::Input d;
        auto ph =
            sceneFilter::read(p->GetRasterBand(1), r, GDT_Float32, -9999.f);
        d.coherence =
            sceneFilter::read(c->GetRasterBand(1), r, GDT_Float32, -9999.f);
        d.raw.resize(ph.size());
        for (size_t i = 0; i < ph.size(); ++i)
          if (std::abs(ph[i]) <= 3.141594f && d.coherence[i] >= 0 &&
              d.coherence[i] <= 1)
            d.raw[i] = std::polar(1.f, ph[i]);
        return d;
      },
      [&](int n) { tick(n * 99 / 100); }, 1024, adaptive, multi);
  int kept = stats.quality["commonPixels"].toInt();
  tick(99);
  QDir d(outDir);
  if (stats.quality.contains("fineWindow"))
    ensure(QFile::rename(temp.filePath("fine_weight.tif"),
                         d.filePath("fine_weight.tif")),
           "细尺度诊断写入失败");
  detail::publish(temp.filePath(a), temp.filePath(b), d.absoluteFilePath(a),
                  d.absoluteFilePath(b));
  return {{"phase", d.absoluteFilePath(a)},
          {"coherence", d.absoluteFilePath(b)},
          {"filter", "Goldstein"},
          {"filterAlpha", alpha},
          {"filterWindow", patch},
          {"input", "unit phasor"},
          {"filterQuality", stats.quality},
          {"adaptiveGoldstein", adaptive},
          {"spectralSmoothing", adaptive ? 3 : 5},
          {"filterCandidateScope", stats.scope},
          {"validPixels", kept},
          {"width", w},
          {"height", h},
          {"unit", "rad"},
          {"coordinateDomain", "radar"}};
}

// Prefer the coarsest balanced grid that can feed the configured workers.
inline int adaptiveEdge(int w, int h, int workers, int halo) {
  for (int edge : {2048, 1536, 1280, 1024}) {
    int count = ((w + edge - 1) / edge) * ((h + edge - 1) / edge);
    if (count >= workers || edge == 1024)
      return std::max(edge, 4 * halo);
  }
  return 2048;
}

inline QJsonObject unwrap(QString phase, QString coherence, QString outDir,
                          QString sourceQsar, QString pol, double threshold,
                          double looks, std::atomic_bool &cancel,
                          std::function<void(int)> progress = {}, int tile = 0,
                          int halo = 128, int workers = 16, int minArea = 100,
                          int maxRegions = 4096, int componentCost = 300) {
  using detail::ensure;
  GDALAllRegister();
  auto p = detail::openRadar(phase), c = detail::openRadar(coherence);
  ensure(p->GetRasterXSize() == c->GetRasterXSize() &&
             p->GetRasterYSize() == c->GetRasterYSize(),
         "相位与相干性尺寸不一致");
  ensure(!outDir.isEmpty() && QDir().mkpath(outDir), "无法创建解缠目录");
  QDir dst(outDir);
  for (auto file : {"unw_phase.tif", "conncomp.tif", "unw_reason.tif",
                    "unw_mask.tif", "unw_reliability.tif"})
    ensure(!dst.exists(file), "成果已经存在");
  experiment::Options o;
  o.phase = phase;
  o.coherence = coherence;
  o.output = outDir;
  o.threshold = threshold;
  o.looks = looks;
  o.nativeRadar = true;
  o.productPol = pol;
  o.source = sourceQsar;
  o.exe = QCoreApplication::applicationDirPath() + "/snaphu.exe";
#ifndef Q_OS_WIN
  if (!QFileInfo(o.exe).isFile())
    o.exe.chop(4);
#endif
  o.filterHistory = "Goldstein";
  o.progress = progress;
  o.parallelLimit = workers;
  ensure(minArea >= 50 && minArea <= 10000 && maxRegions >= 256 &&
             maxRegions <= 16384,
         "连通域参数超出范围");
  o.minimumPixels = minArea;
  o.maxComponents = maxRegions;
  ensure(componentCost >= 200 && componentCost <= 400, "可靠域代价参数无效");
  o.componentCost = componentCost;
  o.refineDomain = true;
  QElapsedTimer sampling;
  sampling.start();
  const bool automatic = tile == 0;
  const auto cfg = compute::policy();
  const int workerBudget =
      std::max(1, std::min({16, workers, cfg.maxJobs,
                            cfg.budget(cfg.unwrap ? cfg.unwrap : 16)}));
  if (automatic)
    tile = adaptiveEdge(p->GetRasterXSize(), p->GetRasterYSize(), workerBudget,
                        halo);
  QJsonObject report;
  QJsonObject plan{{"extraTileRows", 0}, {"componentCost", componentCost}};
  QJsonArray probes, second;
  int reviewed = 0;
  // Probe each parent independently, retaining large easy cores.
  int w = p->GetRasterXSize(), h = p->GetRasterYSize();
  if (automatic && workerBudget >= 4 && tile >= 768 && halo <= tile / 4) {
    int nx = (w + tile - 1) / tile, ny = (h + tile - 1) / tile;
    QJsonArray samples;
    if (qint64(nx) * ny <= 2048 && h / ny >= std::max(768, 6 * halo)) {
      if (compute::current)
        compute::current->label("抽样检查山区残差密度");
      for (int row = 0; row < ny; ++row) {
        int top = int(qint64(row) * h / ny),
            end = int(qint64(row + 1) * h / ny);
        double worst = 0;

        for (int col = 0; col < nx; ++col) {
          ensure(!cancel && (!compute::current || !compute::current->cancel),
                 "已取消");
          int x = int(qint64(col) * w / nx),
              right = int(qint64(col + 1) * w / nx);
          int pixels = 0, cells = 0, residues = 0;
          for (int k : {1, 3, 5, 7}) {
            QRect r(x, top + (end - top) * k / 8 - 8, right - x, 16);
            auto ph =
                sceneFilter::read(p->GetRasterBand(1), r, GDT_Float32, -9999.f);
            auto co =
                sceneFilter::read(c->GetRasterBand(1), r, GDT_Float32, -9999.f);
            auto s = phaseScope::measure(ph.data(), co.data(), nullptr,
                                         r.width(), r.height(), threshold);
            pixels += s["pixels"].toInt();
            cells += s["cells"].toInt();
            residues += s["residues"].toInt();
          }
          double score =
              sceneUnwrap::mosaic::workScore(pixels, cells, residues) *
              (end - top) / 64.;
          bool costly = cells >= 2048 && score >= 1650000.;
          bool hard = difficult(pixels, cells, residues) || costly;
          auto full = [&](QRect r) {
            ensure(!cancel, "已取消");
            auto ph =
                sceneFilter::read(p->GetRasterBand(1), r, GDT_Float32, -9999.f);
            auto co =
                sceneFilter::read(c->GetRasterBand(1), r, GDT_Float32, -9999.f);
            QJsonObject s =
                phaseScope::measure(ph.data(), co.data(), nullptr, r.width(),
                                    r.height(), threshold);
            s["work"] = sceneUnwrap::mosaic::workScore(
                s["pixels"].toDouble(), s["cells"].toDouble(),
                s["residues"].toDouble());
            return s;
          };
          QJsonObject check;
          if (!hard && score >= 1350000.) {
            ++reviewed;
            check = full(QRect(x, top, right - x, end - top));
            hard =
                reviewedHard(check["work"].toDouble(), check["pixels"].toInt(),
                             check["cells"].toInt(), check["residues"].toInt());
          }
          auto budget = [&] {
            return nx * ny + 3 * (int(o.splitParents.size() +
                                      o.splitChildren.size()) +
                                  1) <=
                   4096;
          };
          if (hard && right - x >= std::max(512, 4 * halo) && budget()) {
            int id = row * nx + col;
            o.splitParents.push_back(id);
            for (int k = 0; k < 4; k++) {
              int l = x + (k % 2) * (right - x) / 2,
                  t = top + (k / 2) * (end - top) / 2;
              QRect r(l, t, (k % 2 ? right : x + (right - x) / 2) - l,
                      (k / 2 ? end : top + (end - top) / 2) - t);
              if (std::min(r.width(), r.height()) < std::max(384, 3 * halo))
                continue;
              auto s = full(r);
              bool split =
                  budget() && s["cells"].toInt() >= 8192 &&
                  (s["work"].toDouble() >= 550000. ||
                   s["residues"].toDouble() >= .018 * s["cells"].toDouble());
              if (split)
                o.splitChildren.push_back(4 * id + k);
              s["parent"] = id + 1;
              s["quadrant"] = k + 1;
              s["split"] = split;
              second.append(s);
            }
          }
          probes.append(QJsonObject{{"row", row + 1},
                                    {"column", col + 1},
                                    {"pixels", pixels},
                                    {"cells", cells},
                                    {"residues", residues},
                                    {"estimatedWork", score},
                                    {"fullReview", check},
                                    {"costly", costly},
                                    {"hard", hard}});
          if (cells >= 2048)
            worst = std::max(worst, double(residues) / cells);
        }
        samples.append(worst);
      }
      plan["sampledRowMaxResidueDensity"] = samples;
      plan["splitParentCount"] = int(o.splitParents.size());
    }
  }
  auto sampleMs = sampling.elapsed();
  sceneUnwrap::unwrap(o, {}, cancel, tile, halo, "ALOS1", false, &report);
  for (auto k : plan.keys())
    report[k] = plan.value(k);
  report["reviewCount"] = reviewed;
  report["secondSplitCount"] = int(o.splitChildren.size());
  report["quadrantReviews"] = second;
  report["difficultySamples"] = probes;
  std::vector<double> times;
  QJsonObject slow;
  for (auto t : report["tileTiming"].toArray()) {
    auto v = t.toObject();
    if (v["reused"].toBool() || v["solverStageMs"].toDouble() <= 0)
      continue;
    double ms = v["solverStageMs"].toDouble();
    times.push_back(ms);
    if (ms > slow["solverStageMs"].toDouble())
      slow = v;
  }
  if (!times.empty()) {
    std::sort(times.begin(), times.end());
    double median =
        .5 * (times[times.size() / 2] + times[(times.size() - 1) / 2]);
    report["medianSolveMs"] = median;
    report["slowestSolve"] = slow;
    report["maxToMedianSolve"] = times.back() / median;
  }
  QString a = "unw_phase.tif", b = "conncomp.tif";
  report["residueSamplingMs"] = double(sampleMs);
  report["elapsedMs"] = report["elapsedMs"].toDouble() + sampleMs;
  report["adaptiveGrid"] = automatic;
  report["planningWorkers"] = workerBudget;
  provenance::stamp(dst, report, "UnwrappedPhase", sourceQsar, true);
  report["validPixels"] = report.value("kept");
  report["phase"] = dst.absoluteFilePath(a);
  report["components"] = dst.absoluteFilePath(b);
  return report;
}
} // namespace alosproc
