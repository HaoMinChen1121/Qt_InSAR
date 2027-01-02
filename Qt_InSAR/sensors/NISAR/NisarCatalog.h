#pragma once
#include "sensors/NISAR/NisarBaseline.h"
#include "core/Utilities/Version.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <gdal_priv.h>
#include <memory>
#include <ogr_spatialref.h>
#include <set>
#include <stdexcept>
#include <vector>

namespace nisar68 {
inline QString catalog(QString reportPath, QJsonObject *baseline = nullptr) {
  auto require = [](bool ok, QString message) {
    if (!ok)
      throw std::runtime_error(message.toStdString());
  };
  const QFileInfo info(reportPath);
  const QDir dir = info.absoluteDir();
  QFile report(reportPath);
  require(info.isFile() && report.open(QIODevice::ReadOnly) &&
              report.size() <= 32 * 1024 * 1024,
          "无法读取 NISAR 报告");
  const auto data = QJsonDocument::fromJson(report.readAll()).object();
  const auto kind = data["product"].toString();
  const bool map = kind == "GUNW", wrapped = kind == "RIFG";
  require((map || wrapped || kind == "RUNW") &&
              data.value("mapped").toBool(map) == map,
          "仅支持 GUNW / RUNW / RIFG 提取报告");
  const auto files = data["files"].toObject();
  QStringList keys;
  if (!wrapped)
    keys << "los_mm";
  keys << (wrapped ? "wrapped_phase_rad" : "unwrapped_phase_rad")
       << "coherence";
  if (!wrapped &&
      (files.contains("connected_components") || data["components"].toBool()))
    keys << "connected_components";
  GDALAllRegister();
  QJsonArray bands;
  int width = 0, height = 0;
  double transform[6] = {};
  OGRSpatialReference crs;
  QString pixel;
  for (const auto &key : keys) {
    // Legacy reports contain absolute paths, including Windows separators.
    // Resolve only known sibling TIFFs, even if the original directory exists.
    const QString name = key + ".tif";
    const QFileInfo tif(dir.absoluteFilePath(name));
    require(files.value(key).toString().replace('\\', '/').section('/', -1) ==
                    name &&
                tif.isFile() && !tif.isSymLink(),
            "波段缺失或文件名不符 " + name);
    const char *drivers[] = {"GTiff", nullptr};
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
        static_cast<GDALDataset *>(GDALOpenEx(tif.absoluteFilePath().toUtf8(),
                                              GDAL_OF_RASTER | GDAL_OF_READONLY,
                                              drivers, nullptr, nullptr)),
        GDALClose);
    require(ds && ds->GetRasterCount() == 1, "单波段 TIFF 无效 " + name);
    auto band = ds->GetRasterBand(1);
    const bool label = key == "connected_components", los = key == "los_mm",
               quality = key == "coherence";
    const QString unit = los ? "mm" : (label || quality) ? "1" : "rad";
    const auto type = band->GetRasterDataType();
    const QString actual = QString::fromUtf8(band->GetUnitType());
    require((label ? (type == GDT_UInt16 || type == GDT_UInt32)
                   : type == GDT_Float32) &&
                (actual.isEmpty() || actual == unit) && band->GetScale() == 1 &&
                band->GetOffset() == 0,
            "波段类型、缩放或单位不符 " + name);
    double gt[6] = {};
    const bool located = ds->GetGeoTransform(gt) == CE_None;
    const auto srs = ds->GetSpatialRef();
    const QString registration =
        QString::fromUtf8(ds->GetMetadataItem("AREA_OR_POINT"));
    require(map ? (located && srs && !srs->IsEmpty() &&
                   gt[1] * gt[5] != gt[2] * gt[4])
                : (!located && !srs && !ds->GetGCPCount()),
            "空间域不符 " + name);
    if (bands.isEmpty()) {
      width = ds->GetRasterXSize();
      height = ds->GetRasterYSize();
      if (map) {
        crs = *srs;
        pixel = registration;
        std::copy(gt, gt + 6, transform);
      }
    }
    require(width > 0 && height > 0 && width == ds->GetRasterXSize() &&
                height == ds->GetRasterYSize(),
            "波段尺寸不一致 " + name);
    if (map) {
      require(crs.IsSame(srs) && pixel == registration,
              "坐标系或像素定位不一致 " + name);
      for (int i = 0; i < 6; ++i)
        require(std::isfinite(gt[i]) && gt[i] == transform[i],
                "地理格网不一致 " + name);
    }
    QJsonObject entry{{"file", name},
                      {"width", width},
                      {"height", height},
                      {"layerType", los       ? "displacement"
                                    : quality ? "coherence"
                                    : label   ? "components"
                                              : "phase"},
                      {"unit", unit},
                      {"name", key},
                      {"subSwath", data.value("frequency")},
                      {"polarization", data.value("polarization")},
                      {"defaultVisible", bands.isEmpty()}};
    // Display limits are approximate; no GDAL statistics or sidecars are
    // written.
    int hasNoData = 0;
    const double nodata = band->GetNoDataValue(&hasNoData);
    auto valid = [&](double v) {
      return std::isfinite(v) && (!hasNoData || v != nodata) &&
             (!label || v > 0);
    };
    const int nx = qMin(width, 256), ny = qMin(height, 256);
    std::vector<double> sample(nx * ny);
    require(band->RasterIO(GF_Read, 0, 0, width, height, sample.data(), nx, ny,
                           GDT_Float64, 0, 0) == CE_None,
            "无法读取波段缩略图 " + name);
    sample.erase(std::remove_if(sample.begin(), sample.end(),
                                [&](double v) { return !valid(v); }),
                 sample.end());
    std::sort(sample.begin(), sample.end());
    auto percentile = [&](double fraction) -> QJsonValue {
      if (sample.empty())
        return QJsonValue(QJsonValue::Null);
      const double position = fraction * (sample.size() - 1);
      const size_t lower = size_t(position);
      const double weight = position - lower;
      return sample[lower] * (1 - weight) +
             sample[size_t(std::ceil(position))] * weight;
    };
    entry["display_sample_count"] = int(sample.size());
    entry["p02"] = percentile(.02);
    entry["p98"] = percentile(.98);
    if (label) {
      // A thumbnail can miss isolated components. Read all IDs without
      // converting UInt32 values to float or allocating an image-sized array.
      std::set<quint32> present;
      std::vector<quint32> block(512 * 512);
      for (int y = 0; y < height;) {
        const int h = qMin(height - y, 512);
        for (int x = 0; x < width;) {
          const int w = qMin(width - x, 512);
          require(band->RasterIO(GF_Read, x, y, w, h, block.data(), w, h,
                                 GDT_UInt32, 0, 0) == CE_None,
                  "无法读取连通域 " + name);
          for (int i = 0; i < w * h; ++i)
            if (valid(block[i]))
              present.insert(block[i]);
          x += w;
        }
        y += h;
      }
      QJsonArray classes;
      for (auto id : present)
        classes.append(double(id));
      entry["classes"] = classes;
    }
    bands.append(entry);
  }
  // Auxiliary complex array is not a browsable scalar band.
  if (wrapped && data.contains("raw_complex")) {
    const QFileInfo raw(dir.filePath("wrapped_complex.tif"));
    require(data["raw_complex"]=="wrapped_complex.tif" && raw.isFile() && !raw.isSymLink(),
            "缺少原始复数干涉图");
    const char *drivers[]={"GTiff",nullptr};
    std::unique_ptr<GDALDataset,decltype(&GDALClose)> d(
        static_cast<GDALDataset*>(GDALOpenEx(raw.absoluteFilePath().toUtf8(),GDAL_OF_RASTER|GDAL_OF_READONLY,drivers,nullptr,nullptr)),GDALClose);
    double t[6];
    require(d&&d->GetRasterCount()==1&&d->GetRasterXSize()==width&&d->GetRasterYSize()==height&&
            d->GetRasterBand(1)->GetRasterDataType()==GDT_CFloat32&&!d->GetSpatialRef()&&d->GetGeoTransform(t)!=CE_None&&!d->GetGCPCount(),
            "复数干涉图格网或类型不匹配");
  }
  QJsonObject summary;
  for (QString field :
       {"product", "frequency", "polarization", "coherence_threshold", "sign", "raw_complex", "radarGrid",
        "wavelength_m", "valid_pixels", "source_phase", "reference_roi",
        "reference_mm", "reference_phase_rad", "reference_component",
        "reference_pixels", "components", "physics", "quality", "diagnostics",
        "reference_median_samples", "los_valid_pixels", "reference_mode", "reference_rois", "reference", "corrections",
        "sign_status", "center_frequency_hz", "mm_per_rad", "version"})
    if (data.contains(field))
      summary[field] = data.value(field);
  const auto source = data.value("source").toObject();
  for (QString field :
       {"trackNumber", "frameNumber", "referenceZeroDopplerStartTime",
        "secondaryZeroDopplerStartTime", "orbitPassDirection"})
    if (source.contains(field))
      summary[field] = source.value(field);
  auto regression = xjBaseline(summary, bands);
  if (baseline) *baseline = regression;
  if (!regression.isEmpty()) summary["xj_regression"] = regression;
  const QString target = dir.absoluteFilePath("nisar.qsar");
  if (QFileInfo::exists(target)) {
    QFile previous(target);
    require(!QFileInfo(target).isSymLink() &&
                previous.open(QIODevice::ReadOnly) &&
                QJsonDocument::fromJson(previous.read(32 * 1024 * 1024))
                        .object()["productType"] == "NISAR_" + kind,
            "已有其他同名清单");
  }
  QJsonObject root{
      {"format", "QSAR-1.0"},
      {"schemaVersion", "2.0"},
      {"softwareVersion", INSAR_VERSION},
      {"productType", "NISAR_" + kind},
      {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
      {"radar", !map},
      {"coordinateDomain", map ? "map" : "radar"},
      {"report", info.fileName()},
      {"sourceMaster",
       data.value("A").toString().replace('\\', '/').section('/', -1)},
      {"metadata", QJsonObject{{"nisar", summary}}},
      {"bands", bands}};
  if (!wrapped && data["operation"] == "los")
    root["operation"] = "los";
  QSaveFile output(target);
  const auto bytes = QJsonDocument(root).toJson();
  require(output.open(QIODevice::WriteOnly) &&
              output.write(bytes) == bytes.size() && output.commit(),
          "无法保存 NISAR QSAR");
  return target;
}
} // namespace nisar68
