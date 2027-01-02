#pragma once
#include "domain/Polarization.h"
#include "products/Stage.h"
#include <QRect>
#include <complex>
#include <gdal_priv.h>
#include <memory>
#include <vector>
namespace rifg {
inline QRect window(QString input, QSize size, bool /*filterOnly*/, int fft) {
  auto tokens = input.simplified().split(' ');
  stage::ensure(tokens.size() == 4, "请输入四个整数，依次为列、行、宽、高");
  int v[4];
  for (int i = 0; i < 4; ++i) {
    bool ok = false;
    v[i] = tokens[i].toInt(&ok);
    stage::ensure(ok && v[i] >= 0 && v[i] <= 100000000, "选区参数无效");
  }
  QRect roi(v[0], v[1], v[2], v[3]);
  stage::ensure(roi.width() >= fft && roi.height() >= fft &&
                    QRect(QPoint(), size).contains(roi),
                "选区超出雷达范围或小于 FFT 窗口");
  stage::ensure(qint64(v[2]) * v[3] <= 100000000, "RIFG 处理上限为一亿像元");
  return roi;
}
struct Data {
  std::vector<std::complex<float>> raw;
  std::vector<float> coherence;
  QJsonObject history;
};
inline Data load(QString path, QString pol, QRect roi, bool amplitude = false,
                 QRect looks = {}, bool allowEmpty = false,
                 int *samples = nullptr, double *power = nullptr) {
  auto root = stage::read(path);
  stage::ensure(root["productType"] == "NISAR_RIFG" && root["radar"].toBool(),
                "请选择雷达坐标的 NISAR RIFG");
  auto meta = root["metadata"].toObject()["nisar"].toObject();
  stage::ensure(platform7::linearChannels().contains(pol) &&
                    meta["polarization"] == pol,
                "RIFG 极化不匹配");
  stage::ensure(meta["frequency"] == "A" || meta["frequency"] == "B",
                "无效的 NISAR 频率组");
  const int w = roi.width(), h = roi.height();
  stage::ensure(w > 0 && h > 0 && qint64(w) * h <= 100000000, "RIFG 选区无效");
  QSize size;
  auto read = [&](QString name, QString unit) {
    QJsonObject entry;
    for (auto item : root["bands"].toArray()) {
      auto b = item.toObject();
      if (b["name"] == name && b["polarization"] == pol) {
        stage::ensure(entry.isEmpty(), "重复波段 " + name);
        entry = b;
      }
    }
    QString file = name + ".tif";
    stage::ensure(entry["file"] == file && entry["unit"] == unit,
                  "缺少波段或单位不符 " + name);
    auto full = QFileInfo(path).dir().filePath(file);
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
        (GDALDataset *)GDALOpen(full.toUtf8(), GA_ReadOnly), GDALClose);
    double gt[6];
    stage::ensure(ds && ds->GetRasterCount() == 1 && !ds->GetSpatialRef() &&
                      ds->GetGeoTransform(gt) != CE_None,
                  "无法读取雷达格网 " + full);
    QSize actual(ds->GetRasterXSize(), ds->GetRasterYSize());
    if (!size.isValid())
      size = actual;
    auto band = ds->GetRasterBand(1);
    stage::ensure(
        actual == size &&
            size == QSize(entry["width"].toInt(), entry["height"].toInt()) &&
            QRect(QPoint(), size).contains(roi) &&
            band->GetRasterDataType() == GDT_Float32,
        "RIFG 格网或选区不匹配");
    std::vector<float> a(w * h);
    stage::ensure(band->RasterIO(GF_Read, roi.x(), roi.y(), w, h, a.data(), w,
                                 h, GDT_Float32, 0, 0) == CE_None,
                  full);
    if (!(band->GetMaskFlags() & GMF_ALL_VALID)) {
      std::vector<unsigned char> mask(w * h);
      stage::ensure(band->GetMaskBand()->RasterIO(GF_Read, roi.x(), roi.y(), w,
                                                  h, mask.data(), w, h,
                                                  GDT_Byte, 0, 0) == CE_None,
                    full);
      for (int i = 0; i < w * h; ++i)
        if (!mask[i])
          a[i] = NAN;
    }
    return a;
  };
  auto phase = read("wrapped_phase_rad", "rad");
  Data d;
  d.coherence = read("coherence", "1");
  d.raw.resize(w * h);
  if (amplitude) {
    stage::ensure(meta["raw_complex"] == "wrapped_complex.tif",
                  "需要由新版重新提取 RIFG HDF5 原始复数");
    const QString full = QFileInfo(path).dir().filePath("wrapped_complex.tif");
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> ds(
        (GDALDataset *)GDALOpen(full.toUtf8(), GA_ReadOnly), GDALClose);
    double gt[6];
    stage::ensure(ds && ds->GetRasterCount() == 1 && !ds->GetSpatialRef() &&
                      ds->GetGeoTransform(gt) != CE_None &&
                      size ==
                          QSize(ds->GetRasterXSize(), ds->GetRasterYSize()) &&
                      ds->GetRasterBand(1)->GetRasterDataType() == GDT_CFloat32,
                  "RIFG 原始复数格网或类型不匹配");
    stage::ensure(ds->GetRasterBand(1)->RasterIO(GF_Read, roi.x(), roi.y(), w,
                                                 h, d.raw.data(), w, h,
                                                 GDT_CFloat32, 0, 0) == CE_None,
                  full);
  }
  d.history = meta;
  if (!looks.isNull()) {
    stage::ensure(looks.isValid() && roi.contains(looks),
                  "独立视数样区须在处理范围内");
    int n = 0;
    double sum = 0;
    // Before source phase screening, use only geometry-valid coherence
    // over a user-selected, independently known decorrelated area.
    for (int y = looks.top(); y <= looks.bottom(); ++y)
      for (int x = looks.left(); x <= looks.right(); ++x) {
        double c = d.coherence[(y - roi.y()) * w + x - roi.x()];
        if (c >= 0 && c <= 1) {
          ++n;
          sum += c * c;
        }
      }
    if (samples && power) {
      *samples += n;
      *power += sum;
    } else {
      stage::ensure(n >= 100 && sum > 0,
                    "独立视数估计至少需要 100 个有效相干性样本且不能全零");
      d.history["looksDiagnostic"] = QJsonObject{
          {"estimate", n / sum},
          {"samples", n},
          {"method",
           "1/mean(coherence^2), assumes decorrelated water; diagnostic only"},
          {"radarWindow",
           QJsonArray{looks.x(), looks.y(), looks.width(), looks.height()}}};
    }
  }
  int count = 0;
  for (int i = 0; i < w * h; ++i) {
    auto &c = d.coherence[i];
    if (std::abs(phase[i]) <= 3.141594f && c >= 0 && c <= 1) {
      if (!amplitude)
        d.raw[i] = std::polar(1.f, phase[i]);
      else
        stage::ensure(
            std::isfinite(d.raw[i].real()) && std::isfinite(d.raw[i].imag()) &&
                d.raw[i] != std::complex<float>{} &&
                std::abs(std::remainder(double(std::arg(d.raw[i])) - phase[i],
                                        6.283185307179586)) < 1e-4,
            "原始复数与相位不匹配，请重新提取产品");
      ++count;
    } else {
      c = -9999;
      d.raw[i] = {};
    }
  }
  stage::ensure(allowEmpty || count > 0, "所选 RIFG 区域没有有效相位");
  d.history["sensor"] = "NISAR";
  d.history["product"] = "RIFG";
  d.history["input"] =
      amplitude ? "native complex" : "unit phasor exp(i*phase)";
  d.history["sourceThreshold"] = meta["coherence_threshold"];
  d.history["radarWindow"] = QJsonArray{roi.x(), roi.y(), w, h};
  return d;
}
} // namespace rifg
