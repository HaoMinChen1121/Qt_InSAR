#pragma once
#include "../../InSAR_Unwrap/Experiment.h"
#include "../domain/Provenance.h"
#include "GoldsteinFilter.h"
#include "SceneFilter.h"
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
                          std::function<void(int)> progress) {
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
      {w, h}, alpha, patch, false, 0, temp.filePath(a), temp.filePath(b), {},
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
      [&](int n) { tick(n * 99 / 100); });
  int kept = stats.quality["commonPixels"].toInt();
  tick(99);
  QDir d(outDir);
  detail::publish(temp.filePath(a), temp.filePath(b), d.absoluteFilePath(a),
                  d.absoluteFilePath(b));
  return {{"phase", d.absoluteFilePath(a)},
          {"coherence", d.absoluteFilePath(b)},
          {"filter", "Goldstein"},
          {"filterAlpha", alpha},
          {"filterWindow", patch},
          {"input", "unit phasor"},
          {"filterQuality", stats.quality},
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
                          int maxRegions = 4096) {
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
  const bool automatic = tile == 0;
  const auto cfg = compute::policy();
  const int workerBudget =
      std::max(1, std::min({16, workers, cfg.maxJobs,
                            cfg.budget(cfg.unwrap ? cfg.unwrap : 16)}));
  if (automatic)
    tile = adaptiveEdge(p->GetRasterXSize(), p->GetRasterYSize(), workerBudget,
                        halo);
  QJsonObject report;
  sceneUnwrap::unwrap(o, {}, cancel, tile, halo, "ALOS1", false, &report);
  QString a = "unw_phase.tif", b = "conncomp.tif";
  report["adaptiveGrid"] = automatic;
  report["planningWorkers"] = workerBudget;
  provenance::stamp(dst, report, "UnwrappedPhase", sourceQsar, true);
  report["validPixels"] = report.value("kept");
  report["phase"] = dst.absoluteFilePath(a);
  report["components"] = dst.absoluteFilePath(b);
  return report;
}
} // namespace alosproc
