#pragma once
#include "../../InSAR_Unwrap/Experiment.h"
#include "../domain/Provenance.h"
#include "GoldsteinFilter.h"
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
  return QDir(dir).absoluteFilePath("alos_XXXXXX");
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
  ensure(qint64(w) * h <= 100000000, "请先选择一亿像元以内的干涉区域");
  QTemporaryDir temp(detail::stagePath(outDir));
  ensure(temp.isValid(), "无法创建滤波工作目录");
  auto read = [&](GDALRasterBand *b) {
    std::vector<float> v(w * h);
    ensure(b->RasterIO(GF_Read, 0, 0, w, h, v.data(), w, h, GDT_Float32, 0,
                       0) == CE_None,
           "读取雷达波段失败");
    if (!(b->GetMaskFlags() & GMF_ALL_VALID)) {
      std::vector<unsigned char> mask(w * h);
      auto m = b->GetMaskBand();
      ensure(m && m->RasterIO(GF_Read, 0, 0, w, h, mask.data(), w, h, GDT_Byte,
                              0, 0) == CE_None,
             "读取掩膜失败");
      for (int i = 0; i < w * h; ++i)
        if (!mask[i])
          v[i] = -9999;
    }
    return v;
  };
  auto ph = read(p->GetRasterBand(1)), coh = read(c->GetRasterBand(1));
  tick(5);
  std::vector<std::complex<float>> z(w * h);
  for (int i = 0; i < w * h; ++i)
    if (std::abs(ph[i]) <= 3.141594f && coh[i] >= 0 && coh[i] <= 1)
      z[i] = std::polar(1.f, ph[i]);
  int last = -1;
  auto y =
      sar::goldsteinFilter(z.data(), w, h, alpha, patch, 5, 4096, [&](int n) {
        if (n != last || cancel.load())
          tick(10 + 80 * n / 100);
        last = n;
      });
  ensure(y.size() == z.size(), "Goldstein 滤波失败，请检查 FFTW 支持");
  int kept = 0;
  for (int i = 0; i < w * h; ++i) {
    if (z[i] != std::complex<float>{} && std::norm(y[i]) > 0 &&
        std::isfinite(std::norm(y[i]))) {
      ph[i] = std::arg(y[i]);
      ++kept;
    } else
      ph[i] = coh[i] = -9999;
  }
  ensure(kept > 0, "滤波区域没有有效相位");
  auto save = [&](QString name, float *data) {
    auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    ensure(driver, "缺少 GTiff 驱动");
    detail::Raster ds(driver->Create(temp.filePath(name).toUtf8(), w, h, 1,
                                     GDT_Float32, nullptr),
                      GDALClose);
    ensure(bool(ds), "无法创建滤波波段");
    auto b = ds->GetRasterBand(1);
    ensure(b->SetNoDataValue(-9999) == CE_None &&
               b->RasterIO(GF_Write, 0, 0, w, h, data, w, h, GDT_Float32, 0,
                           0) == CE_None &&
               b->FlushCache() == CE_None,
           "写入滤波波段失败");
  };
  QString a = "filtered_phase.tif", b = "coherence.tif";
  tick(92);
  save(a, ph.data());
  tick(96);
  save(b, coh.data());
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
          {"validPixels", kept},
          {"width", w},
          {"height", h},
          {"unit", "rad"},
          {"coordinateDomain", "radar"}};
}

inline QJsonObject unwrap(QString phase, QString coherence, QString outDir,
                          QString sourceQsar, QString pol, double threshold,
                          double looks, std::atomic_bool &cancel) {
  using detail::ensure;
  GDALAllRegister();
  auto p = detail::openRadar(phase), c = detail::openRadar(coherence);
  ensure(p->GetRasterXSize() == c->GetRasterXSize() &&
             p->GetRasterYSize() == c->GetRasterYSize(),
         "相位与相干性尺寸不一致");
  ensure(qint64(p->GetRasterXSize()) * p->GetRasterYSize() <= 40000000,
         "解缠区域不能超过四千万像元");
  QTemporaryDir stage(detail::stagePath(outDir));
  ensure(stage.isValid(), "无法创建解缠工作目录");
  experiment::Options o;
  o.phase = phase;
  o.coherence = coherence;
  o.output = stage.path();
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
  QDir src = QFileInfo(experiment::produce(o, cancel)).dir(), dst(outDir);
  QFile f(src.filePath("unwrap_quality.json"));
  ensure(f.open(QIODevice::ReadOnly), "无法读取解缠报告");
  auto report = QJsonDocument::fromJson(f.readAll()).object();
  ensure(!report.isEmpty(), "解缠报告格式无效");
  const QString prefix = "S1_" + pol + "_";
  QString a = "unw_phase.tif", b = "conncomp.tif";
  ensure(!cancel.load(), "已取消");
  detail::publish(src.filePath(prefix + a), src.filePath(prefix + b),
                  dst.absoluteFilePath(a), dst.absoluteFilePath(b));
  report["output"] = a;
  provenance::stamp(dst, report, "UnwrappedPhase", sourceQsar, true);
  report["validPixels"] = report.value("kept");
  report["phase"] = dst.absoluteFilePath(a);
  report["components"] = dst.absoluteFilePath(b);
  return report;
}
} // namespace alosproc
