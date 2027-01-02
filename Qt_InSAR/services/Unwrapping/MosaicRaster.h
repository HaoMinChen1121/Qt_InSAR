#pragma once
#include "algorithms/Unwrapping/MosaicGraph.h"
#include "products/ProductDirectory.h"
#include "../../../InSAR_Unwrap/Experiment.h"
#include "core/Task/SceneJobs.h"
#include "domain/PhaseScope.h"
#include "products/Stage.h"
#include <QElapsedTimer>
#include <QRect>
#include <algorithm>
#include <cmath>
#include <gdal_priv.h>
#include <map>
#include <memory>
#include <ogr_spatialref.h>
#include <type_traits>
#include <vector>
namespace sceneUnwrap {
namespace mosaic {
using stage::ensure;
using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
inline DS openRaster(QString path, bool mapGrid = false) {
  const char *drivers[] = {"GTiff", nullptr};
  DS d((GDALDataset *)GDALOpenEx(path.toUtf8(),
                                 GDAL_OF_RASTER | GDAL_OF_READONLY, drivers,
                                 nullptr, nullptr),
       GDALClose);
  double gt[6];
  ensure(d && d->GetRasterCount() == 1 &&
             (mapGrid
                  ? (d->GetSpatialRef() && d->GetGeoTransform(gt) == CE_None)
                  : (!d->GetSpatialRef() && d->GetGeoTransform(gt) != CE_None)),
         "需要单波段雷达栅格 " + path);
  return d;
}
inline DS create(QString path, QSize size, GDALDataType type) {
  auto drv = GetGDALDriverManager()->GetDriverByName("GTiff");
  ensure(drv, "缺少 GTiff");
  DS d(
      drv->Create(path.toUtf8(), size.width(), size.height(), 1, type, nullptr),
      GDALClose);
  ensure(d && d->GetRasterBand(1)->SetNoDataValue(
                  type == GDT_Float32 ? -9999 : 0) == CE_None,
         "无法创建 " + path);
  return d;
}
inline void finish(DS &d) {
  CPLErrorReset();
  d.reset();
  ensure(CPLGetLastErrorType() < CE_Failure, "写入磁盘失败");
}
template <class T>
inline void io(DS &d, QRect r, std::vector<T> &data, GDALRWFlag rw) {
  const int w = r.width(), h = r.height();
  if (rw == GF_Read)
    data.resize(w * h);
  auto type = std::is_same<T, float>::value ? GDT_Float32
              : sizeof(T) == 1              ? GDT_Byte
                                            : GDT_UInt32;
  ensure(data.size() == size_t(w * h) &&
             d->GetRasterBand(1)->RasterIO(rw, r.x(), r.y(), w, h, data.data(),
                                           w, h, type, 0, 0) == CE_None,
         "雷达分块读写失败");
}
struct Block {
  QRect core, extent;
  QString base;
  template <class T>
  std::vector<T> read(QString suffix, QRect r, T empty) const {
    if (base.isEmpty())
      return std::vector<T>(r.width() * r.height(), empty);
    auto d = openRaster(base + suffix + ".tif");
    std::vector<T> a;
    io(d, r.translated(-extent.topLeft()), a, GF_Read);
    return a;
  }
};
inline void compare(const std::vector<Block> &blocks, int i, int j, Graph &g,
                    std::vector<Edge> &edges, bool weighted = false) {
  const auto &a = blocks[i], &b = blocks[j];
  if (a.base.isEmpty() || b.base.isEmpty())
    return;
  auto r = a.extent.intersected(b.extent);
  auto x = a.read("unw_phase", r, -9999.f), y = b.read("unw_phase", r, -9999.f);
  auto u = a.read("conncomp", r, 0u), v = b.read("conncomp", r, 0u);
  std::vector<unsigned char> ga, gb;
  if (weighted) {
    ga = a.read("reliability", r, static_cast<unsigned char>(0));
    gb = b.read("reliability", r, static_cast<unsigned char>(0));
  }
  std::map<std::pair<unsigned, unsigned>, Vote> votes;
  for (size_t k = 0; k < x.size(); ++k)
    if (u[k] && v[k])
      votes[{u[k], v[k]}].add(
          double(x[k]) - y[k],
          weighted
              ? ((ga[k] | gb[k]) & 128
                     ? 1
                     : (1 << std::clamp(int(std::min(ga[k], gb[k])) - 2, 0, 3)))
              : 0);
  for (auto &p : votes)
    edges.push_back(
        {g.id(i, p.first.first), g.id(j, p.first.second), std::move(p.second)});
}
} // namespace mosaic
} // namespace sceneUnwrap
