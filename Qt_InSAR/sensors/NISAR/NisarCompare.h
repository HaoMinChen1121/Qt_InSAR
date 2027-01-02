#pragma once
#include "domain/spatial/PixelGrid.h"
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>

namespace nisar68 {
// Input convention: calibrated LOS, millimetres. Do not change the datum or
// resample.
inline QJsonObject compare(QString a, QString b, QString out) {
  auto check = [](bool ok, const QString &message) {
    if (!ok)
      throw std::runtime_error(message.toUtf8().constData());
  };
  QDir dest(out);
  check(!out.isEmpty() && dest.exists() &&
            dest.entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                           QDir::NoDotAndDotDot)
                .isEmpty(),
        "请选择已有的空输出目录");
  GDALAllRegister();
  using Dataset = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
  auto open = [&](QString path) {
    Dataset ds(static_cast<GDALDataset *>(GDALOpen(path.toUtf8(), GA_ReadOnly)),
               GDALClose);
    check(ds && ds->GetRasterCount() == 1 && ds->GetSpatialRef(),
          "需要带坐标系的单波段 LOS 栅格 " + path);
    auto band = ds->GetRasterBand(1);
    auto unit = QString::fromUtf8(band->GetUnitType()).trimmed().toLower();
    check((unit.isEmpty() || unit == "mm" || unit == "millimetres" ||
           unit == "millimeters") &&
              !GDALDataTypeIsComplex(band->GetRasterDataType()) &&
              band->GetScale() == 1 && band->GetOffset() == 0,
          "仅支持未缩放的实数毫米位移 " + path);
    return ds;
  };
  auto first = open(a), second = open(b);
  const int w = first->GetRasterXSize(), h = first->GetRasterYSize();
  double gt[6], other[6];
  spatial::PixelGrid grid, gridB;
  auto point = [](GDALDataset *ds) {
    return QString::fromUtf8(ds->GetMetadataItem("AREA_OR_POINT")) == "Point";
  };
  check(w == second->GetRasterXSize() && h == second->GetRasterYSize() &&
            first->GetSpatialRef()->IsSame(second->GetSpatialRef()) &&
            point(first.get()) == point(second.get()) &&
            first->GetGeoTransform(gt) == CE_None &&
            second->GetGeoTransform(other) == CE_None && grid.init(gt, w, h) &&
            gridB.init(other, w, h) && grid.aligned(other),
        "两幅 LOS 的尺寸、坐标系、仿射变换及像元约定必须一致");
  QTemporaryDir tmp(dest.absoluteFilePath(".comparison-XXXXXX"));
  check(tmp.isValid(), "无法创建临时目录");
  const QString name = "B_minus_A_mm.tif", path = tmp.filePath(name),
                display = dest.absoluteFilePath(name);
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  check(driver != nullptr, "缺少 GeoTIFF 驱动");
  Dataset result(driver->Create(path.toUtf8(), w, h, 1, GDT_Float64, nullptr),
                 GDALClose);
  check(result && result->SetSpatialRef(first->GetSpatialRef()) == CE_None &&
            result->SetGeoTransform(gt) == CE_None &&
            result->SetMetadataItem("AREA_OR_POINT",
                                    point(first.get()) ? "Point" : "Area") ==
                CE_None,
        "无法创建差值栅格");
  auto band = result->GetRasterBand(1);
  check(band->SetNoDataValue(NAN) == CE_None &&
            band->SetUnitType("mm") == CE_None,
        "无法写入差值单位");
  std::vector<double> x(w), y(w);
  std::vector<GByte> mask(w);
  auto read = [&](GDALDataset *ds, int row, std::vector<double> &v) {
    auto src = ds->GetRasterBand(1);
    check(src->RasterIO(GF_Read, 0, row, w, 1, v.data(), w, 1, GDT_Float64, 0,
                        0) == CE_None,
          "无法读取 LOS");
    int has = 0;
    double nd = src->GetNoDataValue(&has);
    if (src->GetRasterDataType() == GDT_Float32)
      nd = float(nd);
    bool masked = !(src->GetMaskFlags() & GMF_ALL_VALID);
    if (masked) {
      auto m = src->GetMaskBand();
      check(m && m->RasterIO(GF_Read, 0, row, w, 1, mask.data(), w, 1, GDT_Byte,
                             0, 0) == CE_None,
            "无法读取有效像元掩膜");
    }
    for (int i = 0; i < w; ++i)
      if ((masked && !mask[i]) || (has && v[i] == nd))
        v[i] = NAN;
  };
  qint64 n = 0;
  long double sum = 0, absSum = 0, squares = 0;
  double low = std::numeric_limits<double>::infinity(), high = -low;
  for (int row = 0; row < h; ++row) {
    read(first.get(), row, x);
    read(second.get(), row, y);
    for (int i = 0; i < w; ++i) {
      const double d = y[i] - x[i];
      x[i] = std::isfinite(d) ? d : NAN;
      if (!std::isfinite(d))
        continue;
      ++n;
      sum += d;
      absSum += std::abs(d);
      squares += static_cast<long double>(d) * d;
      low = std::min(low, d);
      high = std::max(high, d);
    }
    check(band->RasterIO(GF_Write, 0, row, w, 1, x.data(), w, 1, GDT_Float64, 0,
                         0) == CE_None,
          "无法写入差值栅格");
  }
  check(n > 0, "没有共同有效像元");
  check(band->FlushCache() == CE_None, "保存差值栅格失败");
  result.reset();
  check(QFile::rename(path, display), "无法发布差值栅格");
  return {{"display", display},
          {"operation", "B-A"},
          {"unit", "mm"},
          {"A", QFileInfo(a).absoluteFilePath()},
          {"B", QFileInfo(b).absoluteFilePath()},
          {"width", w},
          {"height", h},
          {"paired", double(n)},
          {"valid_pixels", double(n)},
          {"bias_mm", double(sum / n)},
          {"RMSE_mm", double(std::sqrt(squares / n))},
          {"MAE_mm", double(absSum / n)},
          {"min_mm", low},
          {"max_mm", high}};
}
} // namespace nisar68
