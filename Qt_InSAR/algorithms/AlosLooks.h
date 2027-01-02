#pragma once
#include "AlosPair.h"
namespace alos {
inline void looks(QDir dir, int rx, int ay, std::atomic_bool &stop) {
  using namespace pair690;
  auto src = openSlc(dir.filePath("wrapped_complex.tif"));
  int w = src->GetRasterXSize(), h = src->GetRasterYSize(), nx = w / rx,
      ny = h / ay;
  Dataset dst(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
                  dir.filePath("ml_phase.tif").toUtf8(), nx, ny, 1, GDT_Float32,
                  nullptr),
              GDALClose);
  require(dst && dst->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None,
          "无法创建多视相位");
  std::vector<float> line(nx);
  for (int j = 0; j < ny; j++) {
    require(!stop, "已取消");
    auto block = read(src.get(), QRect(0, j * ay, w, ay));
    for (int i = 0; i < nx; i++) {
      std::complex<double> sum{};
      for (int y = 0; y < ay; y++)
        for (int x = 0; x < rx; x++) {
          auto c = block[y * w + i * rx + x];
          if (good(c))
            sum += std::complex<double>(c);
        }
      line[i] = std::abs(sum) > 0 ? float(std::arg(sum)) : NAN;
    }
    require(dst->GetRasterBand(1)->RasterIO(GF_Write, 0, j, nx, 1, line.data(),
                                            nx, 1, GDT_Float32, 0,
                                            0) == CE_None,
            "多视输出失败");
  }
}
} // namespace alos
