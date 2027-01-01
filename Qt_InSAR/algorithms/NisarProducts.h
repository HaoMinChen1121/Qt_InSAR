#pragma once
#include "NisarReader.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <complex>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <memory>
#include <ogr_spatialref.h>
#include <stdexcept>
#include <vector>

namespace nisar68 {
inline QJsonObject products(Reader &r, QString out, QString freq, QString pol,
                            double threshold, int sign, QRect roi) {
  auto check = [](bool ok, QString msg) {
    if (!ok)
      throw std::runtime_error(msg.toUtf8().constData());
  };
  const bool mapped = r.kind == "GUNW", wrapped = r.kind == "RIFG",
             reference = !roi.isNull();
  check(mapped || wrapped || r.kind == "RUNW", "Expected GUNW, RUNW or RIFG");
  check(threshold >= 0 && threshold <= 1 &&
            (wrapped || sign == 1 || sign == -1),
        "Invalid threshold or LOS sign");
  check(!wrapped || !reference,
        "RIFG has no unwrapped phase for LOS referencing");
  check((freq == "A" || freq == "B") && pol.size() == 2 && !pol.contains('/') &&
            !pol.contains('.'),
        "Invalid frequency or polarization");
  const QString grid =
      r.root + (mapped ? "/grids/frequency" : "/swaths/frequency") + freq;
  const QString base =
      grid + (mapped ? "/unwrappedInterferogram" : "/interferogram");
  const QString layer = base + "/" + pol;
  const QString phase =
      layer + (wrapped ? "/wrappedInterferogram" : "/unwrappedPhase");
  const QString coh = layer + "/coherenceMagnitude",
                cc = layer + "/connectedComponents";
  const bool components = !wrapped && r.has(cc);
  check(!reference || components, "Reference requires connectedComponents");
  const auto dims = r.shape(phase);
  const int height = dims.first, width = dims.second;
  check(width > 0 && height > 0 && r.shape(coh) == dims &&
            (!components || r.shape(cc) == dims),
        "Phase, coherence and component dimensions do not match");
  const QRect extent(0, 0, width, height);
  check(!reference || (roi.isValid() && extent.contains(roi)),
        "Invalid reference rectangle");
  GDALAllRegister();
  OGRSpatialReference crs;
  double gt[6] = {};
  if (mapped) {
    auto field = [&](QString name) -> QString {
      for (const auto &group : {layer, base, grid})
        if (r.has(group + "/" + name))
          return group + "/" + name;
      throw std::runtime_error(("Missing grid field " + name).toStdString());
    };
    auto axis = [&](QString name, int size, double &origin, double &step) {
      auto v = r.axis(field(name + "Coordinates"));
      check(v.size() == size_t(size), "Invalid GUNW coordinate count");
      step = size == 1 ? r.scalar(field(name + "CoordinateSpacing"))
                       : (v.back() - v.front()) / (size - 1);
      check(std::isfinite(step) && step != 0, "Invalid GUNW pixel spacing");
      for (int i = 0; i < size; ++i)
        check(std::abs(v[i] - (v.front() + i * step)) <= std::abs(step) * 1e-4,
              "Irregular GUNW grid");
      origin = v.front() - step / 2;
    };
    axis("x", width, gt[0], gt[1]);
    axis("y", height, gt[3], gt[5]);
    double epsg = r.scalar(field("projection"));
    check(epsg > 0 && epsg < 1000000 && epsg == std::floor(epsg) &&
              crs.importFromEPSG(int(epsg)) == OGRERR_NONE,
          "Invalid GUNW EPSG");
    crs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  }
  double wavelength = 0;
  if (!wrapped) {
    double hz = 0;
    for (const auto &group : {grid, base, layer})
      for (auto key : {"/centerFrequency", "/processedCenterFrequency"})
        if (!hz && r.has(group + key))
          hz = r.scalar(group + key);
    check(hz > 0 && std::isfinite(hz),
          "Missing or invalid center frequency (Hz)");
    wavelength = 299792458.0 / hz;
  }
  const double factor = sign * 1000.0 * wavelength / (4 * 3.141592653589793);
  using V = std::vector<float>;
  // Use identical quality rules for both the reference and the exported tiles.
  auto tiles = [&](QRect area, auto consume) {
    for (int y = area.y(); y <= area.bottom();) {
      int h = qMin(512, area.bottom() - y + 1);
      for (int x = area.x(); x <= area.right();) {
        int w = qMin(512, area.right() - x + 1);
        auto q = r.read(coh, x, y, w, h);
        V p(w * h), c(w * h, 1);
        if (components)
          c = r.read(cc, x, y, w, h);
        if (wrapped) {
          auto z = r.complexData(phase, x, y, w, h);
          for (int i = 0; i < w * h; ++i)
            p[i] = std::isfinite(z[i].real()) && std::isfinite(z[i].imag()) &&
                           z[i] != std::complex<float>()
                       ? std::arg(z[i])
                       : NAN;
        } else
          p = r.read(phase, x, y, w, h);
        for (int i = 0; i < w * h; ++i) {
          if (!(q[i] >= 0 && q[i] <= 1))
            q[i] = NAN;
          if (!(q[i] >= threshold && c[i] > 0 && c[i] < 65535 &&
                std::isfinite(p[i]))) {
            c[i] = 0;
            p[i] = NAN;
          }
        }
        consume(x, y, w, h, p, q, c);
        x += w;
      }
      y += h;
    }
  };
  double median = 0;
  float component = 0;
  qint64 referenceCount = 0;
  if (reference) {
    V samples;
    tiles(roi, [&](int, int, int, int, const V &p, const V &, const V &c) {
      for (size_t i = 0; i < p.size(); ++i)
        if (c[i]) {
          if (component && component != c[i])
            throw std::runtime_error(
                "Select a reference within one connected component");
          component = c[i];
          samples.push_back(p[i]);
        }
    });
    check(!samples.empty(), "No valid reference pixels");
    referenceCount = qint64(samples.size());
    auto mid = samples.begin() + samples.size() / 2;
    std::nth_element(samples.begin(), mid, samples.end());
    median = *mid;
    if (samples.size() % 2 == 0)
      median = (median + *std::max_element(samples.begin(), mid)) / 2;
  }
  QTemporaryDir stage(QDir(out).absoluteFilePath(".nisar-XXXXXX"));
  check(stage.isValid(), "Cannot create temporary product directory");
  QJsonObject files;
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  check(driver != nullptr, "GTiff driver unavailable");
  using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
  auto create = [&](QString name, const char *unit, bool label = false) -> DS {
    QString target = QDir(out).absoluteFilePath(name + ".tif");
    check(!QFileInfo::exists(target), "Output already exists: " + target);
    CPLStringList opts;
    opts.AddString("TILED=YES");
    opts.AddString("COMPRESS=DEFLATE");
    opts.AddString("BIGTIFF=IF_SAFER");
    DS ds(driver->Create(stage.filePath(name + ".tif").toUtf8().constData(),
                         width, height, 1, label ? GDT_UInt16 : GDT_Float32,
                         opts.List()),
          GDALClose);
    check(bool(ds), "Cannot create " + target);
    if (mapped)
      check(ds->SetGeoTransform(gt) == CE_None &&
                ds->SetSpatialRef(&crs) == CE_None,
            "Cannot assign GUNW grid");
    auto b = ds->GetRasterBand(1);
    check(b->SetNoDataValue(label ? 0 : NAN) == CE_None, "Cannot set NoData");
    b->SetUnitType(unit);
    b->SetDescription(name.toUtf8().constData());
    ds->SetMetadataItem("SOURCE_PHASE", phase.toUtf8().constData());
    if (name == "los_mm") {
      ds->SetMetadataItem("POSITIVE", "toward satellite");
      ds->SetMetadataItem("PHASE_SIGN", QByteArray::number(sign).constData());
      ds->SetMetadataItem("REFERENCE_PHASE_RAD",
                          QByteArray::number(median, 'g', 17).constData());
    }
    files[name] = target;
    return ds;
  };
  auto radians =
      create(wrapped ? "wrapped_phase_rad" : "unwrapped_phase_rad", "rad");
  auto quality = create("coherence", "1");
  DS labels(nullptr, GDALClose), los(nullptr, GDALClose);
  if (components)
    labels = create("connected_components", "1", true);
  if (!wrapped)
    los = create("los_mm", "mm");
  qint64 count = 0;
  tiles(extent, [&](int x, int y, int w, int h, V &p, V &q, V &c) {
    auto write = [&](DS &ds, V &v) {
      check(ds->GetRasterBand(1)->RasterIO(GF_Write, x, y, w, h, v.data(), w, h,
                                           GDT_Float32, 0, 0) == CE_None,
            "GeoTIFF write failed");
    };
    write(radians, p);
    write(quality, q);
    if (labels)
      write(labels, c);
    for (int i = 0; i < w * h; ++i) {
      if (!c[i] || (reference && c[i] != component))
        p[i] = NAN;
      else {
        ++count;
        if (!wrapped)
          p[i] = float((p[i] - median) * factor);
      }
    }
    if (los)
      write(los, p);
  });
  check(count > 0, "No valid samples at selected coherence threshold");
  QJsonObject result{
      {"product", r.kind},
      {"frequency", freq},
      {"polarization", pol},
      {"files", files},
      {"display", mapped ? files.value("los_mm").toString() : QString()},
      {"mapped", mapped},
      {"valid_pixels", double(count)},
      {"coherence_threshold", threshold},
      {"source_phase", phase},
      {"components", components}};
  if (!wrapped) {
    result["sign"] = sign;
    result["wavelength_m"] = wavelength;
    if (reference) {
      result["reference_roi"] =
          QJsonArray{roi.x(), roi.y(), roi.width(), roi.height()};
      result["reference_pixels"] = double(referenceCount);
      result["reference_phase_rad"] = median;
      result["reference_mm"] = median * factor;
      if (components)
        result["reference_component"] = int(component);
    }
  }
  CPLErrorReset();
  radians.reset();
  quality.reset();
  labels.reset();
  los.reset();
  check(CPLGetLastErrorType() < CE_Failure, "GeoTIFF close failed");
  QStringList committed;
  for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
    const QString target = it.value().toString();
    if (!QFile::rename(stage.filePath(it.key() + ".tif"), target)) {
      for (const auto &file : committed)
        QFile::remove(file);
      throw std::runtime_error("Cannot publish GeoTIFF outputs");
    }
    committed.append(target);
  }
  return result;
}
} // namespace nisar68
