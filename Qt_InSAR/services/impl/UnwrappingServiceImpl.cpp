#include "UnwrappingServiceImpl.h"
#include "../../../InSAR_Unwrap/Experiment.h"
#include "algorithms/NisarTiles.h"
#include "algorithms/UnwrapRaster.h"
#include "domain/Stage.h"
#include "ui/ComputePanel.h"
#include <QCoreApplication>

UnwrappingServiceImpl::UnwrappingServiceImpl(QObject *parent)
    : IUnwrappingService(parent) {}
void UnwrappingServiceImpl::setParams(const UnwrappingParams &params) {
  mParams = params;
  mCancelled = false;
}
UnwrappingParams UnwrappingServiceImpl::params() const { return mParams; }

void UnwrappingServiceImpl::execute() {
  if (mRunning.exchange(true))
    return;

  QString output;
  try {
    if (mParams.snaphu) {
      auto live = std::make_shared<compute::Live>();
      compute::Bind binding(live.get());
      struct Finish {
        compute::Live *job;
        ~Finish() { job->finished = true; }
      } finish{live.get()};
      auto monitor = [live] {
        if (qobject_cast<QApplication *>(QCoreApplication::instance()))
          QMetaObject::invokeMethod(
              qApp,
              [live] {
                if (!live->finished)
                  (new compute::Monitor(live))->show();
              },
              Qt::QueuedConnection);
      };
      const auto &p = mParams;
      experiment::Options o;
      o.phase = p.phasePath;
      o.coherence = p.coherencePath;
      o.validity = p.validity;
      o.lookup = p.radarLookup;
      o.mapValidity = QFileInfo(p.radarLookup)
                          .dir()
                          .filePath("S1_" + p.polarization + "_validity.tif");
      o.output = p.outputDir;
      o.water = p.maskPath;
      o.threshold = p.coherenceThreshold;
      o.nativeRadar = !p.mapGrid;
      o.looks = p.looks;
      o.mcf = p.mcf;
      o.minimumPixels = p.minRegionSize;
      o.productPol = p.polarization;
      o.source = p.source;
      o.filterHistory = p.filterHistory;
      o.diagnostics = p.diagnostics;
      o.exe = QCoreApplication::applicationDirPath() + "/snaphu.exe";
      o.progress = [this](int n) {
        emit progressChanged(n, QStringLiteral("%1 SNAPHU · %2")
                                    .arg(mParams.polarization)
                                    .arg(n < 20   ? "读取栅格"
                                         : n < 70 ? "网络流解缠"
                                         : n < 82 ? "可靠域筛选"
                                                  : "写入产品"));
      };
      if (!p.nisarWindow.isEmpty()) {
        o.progress = [this](int n) {
          emit progressChanged(n, QStringLiteral("NISAR · 分块解缠与接缝检查"));
        };
        monitor();
        output = nisar14::unwrap(o, p.nisarWindow, mCancelled);
      } else {
        GDALAllRegister();
        bool projectMask = false;
        if (o.nativeRadar && !o.water.isEmpty()) {
          sceneUnwrap::mosaic::DS mask(static_cast<GDALDataset *>(GDALOpen(
                                           o.water.toUtf8(), GA_ReadOnly)),
                                       GDALClose);
          stage::ensure(bool(mask), "无法打开水体掩膜");
          projectMask = mask->GetSpatialRef() != nullptr;
        }
        o.progress = [this](int n) {
          emit progressChanged(
              n, QStringLiteral("Sentinel-1 · SNAPHU 解缠与接缝检查"));
        };
        if (!projectMask)
          monitor();
        output = projectMask ? experiment::produce(o, mCancelled)
                             : sceneUnwrap::unwrap(o, {}, mCancelled, 2048, 128,
                                                   "S1", p.mapGrid);
      }
      emit progressChanged(100, QStringLiteral("SNAPHU 产品完成"));
    } else {
      auto phase = unwrap::run(mParams, [this](int percent) {
        if (mCancelled)
          throw std::runtime_error("Unwrap cancelled");
        emit progressChanged(
            percent,
            QStringLiteral("%1 质量引导解缠").arg(mParams.polarization));
      });
      auto dir = QFileInfo(phase).dir();
      auto report = stage::read(dir.filePath("unwrap_quality.json"));
      QString prefix = "S1_" + mParams.polarization + "_";
      QJsonArray bands;
      for (QString k : QStringList{"unw_phase", "mask", "components", "reason",
                                   "local_phase", "rewrap_error"}) {
        auto name = prefix + k + ".tif";
        if (!dir.exists(name))
          continue;
        std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
            (GDALDataset *)GDALOpen(dir.filePath(name).toUtf8(), GA_ReadOnly),
            GDALClose);
        stage::ensure(bool(ds), name);
        bands.append(stage::band(
            name, mParams.polarization, k.endsWith("phase") ? "phase" : k,
            ds->GetRasterXSize(), ds->GetRasterYSize(), k == "unw_phase"));
      }
      report["filter"] = mParams.filterHistory;
      stage::publish(dir, "unwrapped", "UnwrappedPhase", mParams.source,
                     !mParams.mapGrid, bands, report);
      output = dir.filePath("unwrapped.qsar");
    }
  } catch (const std::exception &e) {
    emit errorOccurred(QString::fromUtf8(e.what()));
  }
  mRunning = false;
  emit finished(!output.isEmpty(), output);
}
void UnwrappingServiceImpl::cancel() { mCancelled = true; }
bool UnwrappingServiceImpl::isRunning() const { return mRunning; }
