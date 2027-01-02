#pragma once
#include "AlosPair.h"
namespace alos {
inline void looks(QDir dir, int rx, int ay, std::atomic_bool &stop,
                  QString source = {}, QString coherence = {},
                  QJsonObject *qa = nullptr) {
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
  for (int j = 0; j < ny; j++) {
    require(!stop, "已取消");
    auto block = read(src.get(), QRect(0, j * ay, w, ay));
    if (co)
      require(co->GetRasterBand(1)->RasterIO(GF_Read, 0, j * ay, w, ay,
                                             values.data(), w, ay, GDT_Float32,
                                             0, 0) == CE_None,
              "读取相干性失败");
    for (int i = 0; i < nx; i++) {
      std::complex<double> sum{};
      int support = 0;
      double mean = 0;
      for (int y = 0; y < ay; y++)
        for (int x = 0; x < rx; x++) {
          auto c = block[y * w + i * rx + x];
          float v = values[y * w + i * rx + x];
          if (good(c) && (!co || (v >= 0 && v <= 1))) {
            sum += std::complex<double>(c);
            mean += v;
            ++support;
          }
        }
      bool reliable = std::abs(sum) > 0 && (!co || 2 * support >= rx * ay);
      if (reliable) {
        ++kept;
        coherenceSum += mean / support;
      } else if (2 * support < rx * ay) {
        ++weak;
      } else {
        ++cancelled;
      }
      quality[i] = reliable ? float(mean / support) : NAN;
      line[i] = reliable ? float(std::arg(sum)) : NAN;
    }
    if (out)
      require(out->GetRasterBand(1)->RasterIO(GF_Write, 0, j, nx, 1,
                                              quality.data(), nx, 1,
                                              GDT_Float32, 0, 0) == CE_None,
              "写入多视相干性失败");
    require(dst->GetRasterBand(1)->RasterIO(GF_Write, 0, j, nx, 1, line.data(),
                                            nx, 1, GDT_Float32, 0,
                                            0) == CE_None,
            "多视输出失败");
  }
  if (qa && co) {
    *qa = QJsonObject{{"insufficientSupport", double(weak)},
                      {"zeroComplexSum", double(cancelled)},
                      {"validPixels", double(kept)},
                      {"discardedBottomRows", h % ay},
                      {"discardedRightColumns", w % rx}};
    if (kept)
      (*qa)["meanCoherence"] = coherenceSum / kept;
  }
}
} // namespace alos
