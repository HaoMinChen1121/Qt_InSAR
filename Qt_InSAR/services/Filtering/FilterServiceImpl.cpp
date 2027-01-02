#include "services/Filtering/FilterServiceImpl.h"
#include "products/ProductDirectory.h"
#include "sensors/NISAR/RifgBaseline.h"
#include "sensors/NISAR/RifgInput.h"
#include "algorithms/Filtering/SceneFilter.h"
#include "products/Stage.h"

#include "algorithms/Filtering/GoldsteinFilter.h"
#include "domain/SarComplexTypes.h"
#include "products/ProductManager.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

FilterServiceImpl::FilterServiceImpl(QObject *parent)
    : IFilterService(parent) {}

void FilterServiceImpl::setParams(const FilterParams &params) {
  mParams = params;
  mCancelled = false;
}
FilterParams FilterServiceImpl::params() const { return mParams; }

void FilterServiceImpl::preview() {
  // TODO: 512×512 子集快速预览 (Phase 5)
  emit previewReady(QString());
}

#include <QTemporaryDir>
#include <memory>
#include <stdexcept>
void FilterServiceImpl::execute() {
  if (mRunning.exchange(true))
    return;

  QString output;
  try {
    GDALAllRegister();
    auto check = [&](bool ok) {
      if (mCancelled)
        throw std::runtime_error("Filter cancelled");
      if (!ok)
        throw std::runtime_error("Goldstein filter or raster I/O failed");
    };
    using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
    using Z = std::complex<float>;
    const bool nisar = !mParams.rifgWindow.isNull();
    int w = mParams.rifgWindow.width(), h = mParams.rifgWindow.height();
    rifg::Data data;
    DS src(nullptr, GDALClose), co(nullptr, GDALClose),
        valid(nullptr, GDALClose);
    if (nisar) {
      data.history = stage::read(mParams.inputProductId)["metadata"]
                         .toObject()["nisar"]
                         .toObject();
      check(mParams.looksWindow.isNull() ||
            mParams.rifgWindow.contains(mParams.looksWindow));
    } else {
      src.reset(static_cast<GDALDataset *>(
          GDALOpen(mParams.complexPath.toUtf8(), GA_ReadOnly)));
      double geo[6];
      check(src && src->GetRasterCount() == 1 && !src->GetSpatialRef() &&
            src->GetGeoTransform(geo) != CE_None &&
            src->GetRasterBand(1)->GetRasterDataType() == GDT_CFloat32);
      w = src->GetRasterXSize();
      h = src->GetRasterYSize();
    }
    QString path = mParams.outputDir.isEmpty()
                       ? QFileInfo(mParams.inputProductId).absolutePath()
                       : mParams.outputDir;
    check(QDir().mkpath(path));
    productdir::Run dir(path, nisar ? "NISAR" : "S1", "04_FILTER",
                        mParams.inputProductId, {}, mParams.polarization);
    check(dir.isValid());
    const QString pol = mParams.polarization;
    const QString prefix =
        (nisar ? "NISAR_" + data.history["frequency"].toString() + "_"
               : QStringLiteral("S1_")) +
        pol + "_";
    QString base = dir.filePath(prefix + "ifg_filtered");
    const auto parent = QFileInfo(mParams.inputProductId).absoluteDir();
    QJsonArray bands;
    auto add = [&](QString file, QString type, bool visible = false) {
      auto item = stage::band(file, pol, type, w, h, visible);
      if (nisar) {
        item["subSwath"] = data.history["frequency"];
        item["unit"] = type == "phase" ? "rad" : "1";
      }
      bands.append(item);
    };
    add(prefix + "ifg_filtered_phase.tif", "phase", true);
    if (mParams.saveComplex)
      add(prefix + "ifg_filtered.tif", "complex");
    if (nisar) {

      add(prefix + "coh.tif", "coherence");

    } else
      for (QString key : QStringList{"coh", "corr", "validity"}) {
        QString file = prefix + key + ".tif",
                source = parent.filePath("radar/" + file);
        if (!QFileInfo(source).isFile() && key != "coh")
          continue;
        stage::ensure(QFile::copy(source, dir.filePath(file)), source);
        add(file, key == "coh"    ? "coherence"
                  : key == "corr" ? "phase_concentration"
                                  : "validity");
      }
    check(true);
    if (!nisar) {
      co = sceneUnwrap::mosaic::openRaster(dir.filePath(prefix + "coh.tif"));
      auto path = dir.filePath(prefix + "validity.tif");
      if (QFileInfo::exists(path))
        valid = sceneUnwrap::mosaic::openRaster(path);
      for (auto ds : {co.get(), valid.get()})
        if (ds)
          check(ds->GetRasterXSize() == w && ds->GetRasterYSize() == h);
    }
    int samples = 0, last = -1;
    double power = 0;
    auto stats = sceneFilter::run(
        {w, h}, mParams.goldsteinAlpha, mParams.goldsteinWindowSize,
        nisar && mParams.rifgAmplitude, mParams.coherenceThreshold,
        base + "_phase.tif",
        nisar ? dir.filePath(prefix + "coh.tif") : QString(),
        mParams.saveComplex ? base + ".tif" : QString(),
        [&](QRect r, QRect core) {
          check(true);
          sceneFilter::Input d;
          if (nisar) {
            auto rect = r.translated(mParams.rifgWindow.topLeft());
            core.translate(mParams.rifgWindow.topLeft());
            auto part = rifg::load(
                mParams.inputProductId, pol, rect, mParams.rifgAmplitude,
                core.intersected(mParams.looksWindow), true, &samples, &power);
            data.history = part.history;
            d.raw = std::move(part.raw);
            d.coherence = std::move(part.coherence);
          } else {
            d.raw =
                sceneFilter::read(src->GetRasterBand(1), r, GDT_CFloat32, Z{});
            for (auto &z : d.raw)
              if (!std::isfinite(std::norm(z)))
                z = {};
            d.coherence = sceneFilter::read(co->GetRasterBand(1), r,
                                            GDT_Float32, -9999.f);
            if (valid)
              d.validity = sceneFilter::read(valid->GetRasterBand(1), r,
                                             GDT_Float32, -9999.f);
          }
          return d;
        },
        [&](int n) {
          check(true);
          if (last != n)
            emit progressChanged(n * 95 / 100,
                                 QStringLiteral("Goldstein 分块滤波"));
          last = n;
        });
    auto qa = stats.quality, scope = stats.scope;
    if (nisar) {
      auto r = mParams.rifgWindow, l = mParams.looksWindow;
      data.history["radarWindow"] = QJsonArray{r.x(), r.y(), w, h};
      if (!l.isNull()) {
        stage::ensure(samples >= 100 && power > 0,
                      "独立视数样区有效样本不足或全零");
        data.history["looksDiagnostic"] = QJsonObject{
            {"samples", samples},
            {"estimate", samples / power},
            {"method", "1/mean(coherence^2), assumes decorrelated water; "
                       "diagnostic only"},
            {"radarWindow", QJsonArray{l.x(), l.y(), l.width(), l.height()}}};
      }
      qa["rifg"] = data.history;
      qa["xj_regression"] = rifg::baseline(mParams, qa);
    }
    stage::publish(
        QDir(dir.path()), "filtered", "FilteredPhase", mParams.inputProductId,
        true, bands,
        {{"polarization", pol},
         {"width", w},
         {"height", h},
         {"filter", "Goldstein"},
         {"commonScope", scope},
         {"filterQuality", qa},
         {"filterAlpha", mParams.goldsteinAlpha},
         {"filterWindow", mParams.goldsteinWindowSize},
         {"radarLookup",
          nisar ? QString()
                : parent.filePath("geocoded/" + prefix + "radar_index.tif")},
         {"unit", "rad"}});
    check(true);
    if (nisar) {
      auto manifest = stage::read(dir.filePath("filtered.qsar"));
      check(!manifest.isEmpty());
      manifest["nisar"] = data.history;
      stage::save(dir.filePath("filtered.qsar"), manifest);
    }
    emit progressChanged(100, QStringLiteral("滤波产品已写入"));
    dir.setAutoRemove(false);
    output = dir.filePath("filtered.qsar");
  } catch (const std::exception &e) {
    emit errorOccurred(QString::fromUtf8(e.what()));
  }
  mRunning = false;
  emit finished(!output.isEmpty(), output);
}
void FilterServiceImpl::cancel() { mCancelled = true; }
bool FilterServiceImpl::isRunning() const { return mRunning; }
