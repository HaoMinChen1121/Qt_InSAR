#include "products/ProductDirectory.h"
#pragma once
#include "products/Stage.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <gdal_priv.h>
#include <map>
#include <memory>
#include <random>
#include <vector>
namespace nisar14 {
namespace runw {
using stage::ensure;
using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
struct Grid {
  int w, h, x = 0, y = 0;
  double r, dr, t, dt, epoch;
  DS phase{nullptr, GDALClose}, cc{nullptr, GDALClose};
  QJsonObject meta;
  Grid(QString path, bool official) {
    auto root = stage::read(path);
    ensure(root["radar"].toBool() &&
               root["productType"] ==
                   (official ? "NISAR_RUNW" : "UnwrappedPhase"),
           official ? "对照请选择官方 RUNW 的 nisar.qsar"
                    : "本地请选择 NISAR 雷达解缠的 unwrapped.qsar");
    meta = official ? root["metadata"].toObject()["nisar"].toObject()
                    : root["nisar"].toObject();
    auto grid = meta["radarGrid"].toObject();
    ensure(grid["available"].toBool() && grid["epochMs"].isDouble(),
           "缺少雷达物理格网，请用新版从两份 H5 重新提取并解缠 " +
               grid["reason"].toString());
    epoch = grid["epochMs"].toDouble();
    auto range = grid["slantRange"].toObject(),
         time = grid["zeroDopplerTime"].toObject();
    r = range["origin"].toDouble(NAN);
    dr = range["spacing"].toDouble();
    t = time["origin"].toDouble(NAN);
    dt = time["spacing"].toDouble();
    w = range["count"].toInt();
    h = time["count"].toInt();
    ensure(std::isfinite(r) && std::isfinite(t) && dr > 0 && dt > 0 && w > 0 &&
               h > 0 && w <= 1000000 && h <= 1000000,
           "雷达轴异常");
    if (!official) {
      auto a = meta["radarWindow"].toArray();
      ensure(a.size() == 4, "缺少解缠选区偏移");
      x = a[0].toInt(-1);
      y = a[1].toInt(-1);
      int nx = a[2].toInt(), ny = a[3].toInt();
      ensure(x >= 0 && y >= 0 && nx > 0 && ny > 0 && nx <= w - x && ny <= h - y,
             "解缠选区越界");
      w = nx;
      h = ny;
    }
    for (auto obj : root["bands"].toArray()) {
      auto b = obj.toObject();
      QString type = b["layerType"].toString();
      if (type != "phase" && type != "components")
        continue;
      auto &d = type == "phase" ? phase : cc;
      if (d)
        continue;
      auto file = b["file"].toString();
      ensure(file == QFileInfo(file).fileName() && file.endsWith(".tif") &&
                 b["polarization"] == meta["polarization"],
             "波段文件或极化不符");
      auto full = QFileInfo(path).dir().filePath(file);
      const char *drivers[] = {"GTiff", nullptr};
      d.reset((GDALDataset *)GDALOpenEx(full.toUtf8(),
                                        GDAL_OF_RASTER | GDAL_OF_READONLY,
                                        drivers, nullptr, nullptr));
      double gt[6];
      ensure(d && d->GetRasterCount() == 1 && d->GetRasterXSize() == w &&
                 d->GetRasterYSize() == h && !d->GetSpatialRef() &&
                 d->GetGeoTransform(gt) != CE_None,
             "雷达波段尺寸或坐标异常 " + file);
    }
    ensure(phase && cc, "对比要求解缠相位及连通域波段");
  }
  std::vector<float> p;
  std::vector<unsigned> c;
  void read(int row) {
    p.resize(w);
    c.resize(w);
    auto b = phase->GetRasterBand(1);
    ensure(b->RasterIO(GF_Read, 0, row, w, 1, p.data(), w, 1, GDT_Float32, 0,
                       0) == CE_None &&
               cc->GetRasterBand(1)->RasterIO(GF_Read, 0, row, w, 1, c.data(),
                                              w, 1, GDT_UInt32, 0,
                                              0) == CE_None,
           "读取对照栅格失败");
    int nd = 0;
    float fill = float(b->GetNoDataValue(&nd));
    int hasCCFill = 0;
    const double ccFill = cc->GetRasterBand(1)->GetNoDataValue(&hasCCFill);
    for (int i = 0; i < w; ++i)
      if ((hasCCFill && c[i] == ccFill) || !std::isfinite(p[i]) ||
          (nd && p[i] == fill) || p[i] == -9999)
        c[i] = 0;
  }
};
struct Pair {
  std::vector<double> values;
  qint64 n = 0;
  double median = 0;
};
inline int nearest(double index, int limit) {
  if (!(index >= -.5 && index < limit - .5))
    return -1;
  return int(std::floor(index + .5));
}
} // namespace runw
inline QJsonObject compareRunw(QString localUnwrappedQsar,
                               QString officialNisarQsar, QString dest,
                               const std::atomic_bool *stop = nullptr) {
  using namespace runw;
  GDALAllRegister();
  Grid a(localUnwrappedQsar, false), b(officialNisarQsar, true);
  for (QString key : {"trackNumber", "frameNumber", "frequency", "polarization",
                      "referenceZeroDopplerStartTime",
                      "secondaryZeroDopplerStartTime", "orbitPassDirection"}) {
    auto value = a.meta[key].toVariant().toString();
    ensure(!value.isEmpty() && value == b.meta[key].toVariant().toString(),
           "场景不一致或缺失字段 " + key);
  }
  productdir::Run tmp(dest,"NISAR","08_RUNW_COMPARE",localUnwrappedQsar,{},a.meta["polarization"].toString());
  ensure(tmp.isValid(), "无法创建对比输出目录");
  auto create = [&](QString name, QString unit) {
    auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    ensure(driver, "找不到 GeoTIFF 驱动");
    DS d(driver->Create(tmp.filePath(name).toUtf8(), b.w, b.h, 1, GDT_Float32,
                        nullptr),
         GDALClose);
    ensure(d && d->GetRasterBand(1)->SetNoDataValue(NAN) == CE_None &&
               d->GetRasterBand(1)->SetUnitType(unit.toUtf8()) == CE_None,
           "无法创建对比栅格");
    return d;
  };
  auto diff = create("difference_rad.tif", "rad"),
       cycles = create("cycle_candidate.tif", "cycle");
  std::vector<int> ix(b.w);
  for (int i = 0; i < b.w; ++i)
    ix[i] = nearest((b.r - a.r + b.dr * i) / a.dr - a.x, a.w);
  std::map<std::pair<unsigned, unsigned>, Pair> pairs;
  constexpr double tau = 6.283185307179586;
  std::vector<float> delta(b.w), offset(b.w);
  std::mt19937_64 gen(6814);
  qint64 samples = 0, total = 0, n = 0, count = 0;
  double sum = 0, ss = 0, rawSS = 0;
  // Each connected-component pair has its own unconstrained phase datum.
  // Retain raw median offsets and only classify residual jumps after centering.
  for (int pass = 0; pass < 2; ++pass) {
    for (int j = 0; j < b.h; ++j) {
      ensure(!stop || !*stop, "已取消 RUNW 对比");
      int y = nearest(
          ((b.epoch - a.epoch) / 1000. + b.t - a.t + j * b.dt) / a.dt - a.y,
          a.h);
      std::fill(delta.begin(), delta.end(), NAN);
      std::fill(offset.begin(), offset.end(), NAN);
      if (y >= 0) {
        a.read(y);
        b.read(j);
        for (int i = 0; i < b.w; ++i) {
          int x = ix[i];
          if (x < 0 || !a.c[x] || !b.c[i])
            continue;
          double v = double(a.p[x]) - b.p[i];
          auto &entry = pairs[{a.c[x], b.c[i]}];
          if (!pass) {
            ++entry.n;
            ++total;
            rawSS += v * v;
            if (entry.values.size() < 65536) {
              ensure(++samples <= 4000000 && pairs.size() <= 100000,
                     "连通域过多，请缩小选区");
              entry.values.push_back(v);
            } else {
              qint64 pick =
                  std::uniform_int_distribution<qint64>(0, entry.n - 1)(gen);
              if (pick < 65536)
                entry.values[size_t(pick)] = v;
            }
          } else if (entry.n >= 32) {
            double d = v - entry.median;
            ++n;
            sum += d;
            ss += d * d;
            delta[i] = float(d);
            double k = std::round(d / tau);
            if (std::abs(d - k * tau) <= .35) {
              offset[i] = float(k);
              if (k != 0)
                ++count;
            }
          }
        }
      }
      if (pass)
        ensure(diff->GetRasterBand(1)->RasterIO(GF_Write, 0, j, b.w, 1,
                                                delta.data(), b.w, 1,
                                                GDT_Float32, 0, 0) == CE_None &&
                   cycles->GetRasterBand(1)->RasterIO(
                       GF_Write, 0, j, b.w, 1, offset.data(), b.w, 1,
                       GDT_Float32, 0, 0) == CE_None,
               "写入对比栅格失败");
    }
    if (!pass) {
      ensure(total > 0, "物理格网无共同有效样本");
      for (auto &kv : pairs) {
        auto &p = kv.second;
        auto &v = p.values;
        std::sort(v.begin(), v.end());
        p.median = .5 * (v[(v.size() - 1) / 2] + v[v.size() / 2]);
      }
    }
  }
  ensure(n > 0, "每个连通域组合至少需要 32 个共同样本");
  CPLErrorReset();
  diff.reset();
  cycles.reset();
  ensure(CPLGetLastErrorType() < CE_Failure, "关闭对比栅格失败");
  QJsonArray summary;
  for (const auto &kv : pairs)
    summary.append(QJsonObject{{"local", double(kv.first.first)},
                               {"official", double(kv.first.second)},
                               {"pixels", double(kv.second.n)},
                               {"medianSamples", int(kv.second.values.size())},
                               {"rawMedianRad", kv.second.median}});
  QJsonObject report{
      {"version", INSAR_VERSION},
      {"local", localUnwrappedQsar},
      {"official", officialNisarQsar},
      {"output", tmp.path()},
      {"grid", b.meta["radarGrid"]},
      {"localGrid", a.meta["radarGrid"]},
      {"localWindow", a.meta["radarWindow"]},
      {"frequency", a.meta["frequency"]},
      {"polarization", a.meta["polarization"]},
      {"smallPairExcludedPixels", double(total - n)},
      {"sampling", "official RUNW centers to nearest local pixel using slant "
                   "range and zero Doppler UTC"},
      {"reference",
       "local minus official, subtract per-component pair median (minimum 32)"},
      {"pairs", summary},
      {"commonPixels", double(total)},
      {"rawRmseRad", std::sqrt(rawSS / total)},
      {"alignedPixels", double(n)},
      {"biasRad", sum / n},
      {"rmseRad", std::sqrt(ss / n)},
      {"cycleCandidates", double(count)},
      {"cycleToleranceRad", .35},
      {"difference", "difference_rad.tif"},
      {"cycles", "cycle_candidate.tif"}};
  stage::save(tmp.filePath("report.json"), report);
  tmp.setAutoRemove(false);
  return report;
}
} // namespace nisar14
