#include "products/ProductDirectory.h"
#pragma once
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
constexpr double tau = 6.283185307179586;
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
inline double workScore(double pixels, double cells, double residues) {
  return pixels + 5. * std::max(0., pixels - cells) +
         180. * residues * (1. + 50. * residues / std::max(1., cells));
}
struct Vote {
  int n = 0, agree = 0, cycles = 0;
  std::map<int, int> bins;
  std::map<int, int> confidence;
  int weight = 0;
  double priority() const {
    if (!weight)
      return agree;
    auto it = confidence.find(cycles);
    if (it == confidence.end())
      return 0;
    return double(it->second) * it->second / weight;
  }
  void add(double d, int strength = 0) {
    weight += strength;
    ++n;
    if (!std::isfinite(d) || std::abs(d) > 1e8)
      return;
    int k = int(std::round(d / tau));
    if (std::abs(d - tau * k) > .05)
      return;
    if (strength)
      confidence[k] += strength;
    int v = ++bins[k];
    if (v > agree) {
      agree = v;
      cycles = k;
    }
  }
  bool supportsPath(qint64 expected) const {
    if (expected < -100000000 || expected > 100000000)
      return false;
    auto b = bins.find(int(expected)), w = confidence.find(int(expected)),
         peak = confidence.find(cycles);
    return b != bins.end() && b->second >= 16 && 10LL * b->second >= n &&
           w != confidence.end() && peak != confidence.end() &&
           w->second > peak->second;
  }
  bool strong() const { return n >= 16 && agree >= .8 * n; }
};
struct Edge {
  int a, b;
  Vote vote;
};
// Weighted union-find. delta is the correction (cycles) relative to the parent.
struct Graph {
  struct Node {
    int parent, rank = 0;
    qint64 delta = 0;
  };
  std::vector<Node> nodes;
  std::map<std::pair<int, unsigned>, int> ids;
  int id(int t, unsigned cc) {
    auto key = std::make_pair(t, cc);
    auto p = ids.emplace(key, int(nodes.size()));
    if (p.second)
      nodes.push_back({p.first->second});
    return p.first->second;
  }
  int root(int i) {
    auto &n = nodes[i];
    int p = n.parent;
    if (p != i) {
      n.parent = root(p);
      n.delta += nodes[p].delta;
    }
    return n.parent;
  }
  // correction(b) - correction(a) = round((raw(a) - raw(b))/tau)
  bool link(int a, int b, int k) {
    int u = root(a), v = root(b);
    qint64 d = k + nodes[a].delta - nodes[b].delta;
    if (u == v)
      return d == 0;
    if (nodes[u].rank < nodes[v].rank) {
      std::swap(u, v);
      d = -d;
    }
    nodes[v].parent = u;
    nodes[v].delta = d;
    if (nodes[u].rank == nodes[v].rank)
      ++nodes[u].rank;
    return true;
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
inline QString unwrap(const experiment::Options &o, QRect roi,
                      const std::atomic_bool &stop, int tile = 2048,
                      int overlap = 128, QString sensor = "NISAR",
                      bool mapGrid = false, QJsonObject *alosReport = nullptr) {
  using namespace mosaic;
  QElapsedTimer timer;
  timer.start();
  auto live = compute::current;
  auto cfg = compute::policy();
  auto tick = [&](int n) {
    ensure(!stop.load(), "已取消分块解缠");
    if (live) {
      live->percent = n;
      ensure(!live->cancel, "已取消");
    }
    if (o.progress)
      o.progress(n);
    ensure(!stop.load(), "已取消分块解缠");
  };
  tick(0);
  GDALAllRegister();
  ensure(tile >= 64 && tile <= 4096 && overlap >= 4 && overlap <= tile / 4,
         "分块边长或重叠宽度无效");
  ensure(QStringList{"VV", "HH", "HV", "VH"}.contains(o.productPol) &&
             !o.output.isEmpty() && QDir().mkpath(o.output),
         "极化或输出目录无效");
  auto input = openRaster(o.phase, mapGrid);
  double gt[6]{};
  QByteArray wkt;
  if (mapGrid) {
    ensure(sensor == "S1" && roi.isNull(), "地图格网仅支持完整输入");
    ensure(input->GetGeoTransform(gt) == CE_None, "缺少地图仿射参数");
    wkt = input->GetProjectionRef();
  }
  QSize size(input->GetRasterXSize(), input->GetRasterYSize());
  if (roi.isNull())
    roi = QRect(QPoint(), size);
  int w = roi.width(), h = roi.height();
  ensure(w >= 8 && h >= 8 && QRect(QPoint(), size).contains(roi) &&
             qint64(w) * h <= 1000000000,
         "雷达选区越界或尺寸无效");
  QJsonObject meta;
  QString freq, prefix = "S1_" + o.productPol + "_";
  if (sensor == "NISAR") {
    auto root = stage::read(o.source);
    ensure(root["productType"] == "FilteredPhase" && root["radar"].toBool(),
           "需要雷达滤波产品");
    meta = root["nisar"].toObject();
    if (meta.isEmpty())
      meta = stage::read(QFileInfo(o.source).dir().filePath(
          "filtered_quality.json"))["filterQuality"]
                 .toObject()["rifg"]
                 .toObject();
    auto window = meta["radarWindow"].toArray();
    ensure(window.size() == 4 && window.at(0).toInt(-1) >= 0 &&
               window.at(1).toInt(-1) >= 0 &&
               qint64(window.at(0).toInt()) + size.width() <= 2147483647 &&
               qint64(window.at(1).toInt()) + size.height() <= 2147483647 &&
               window.at(2).toInt() == size.width() &&
               window.at(3).toInt() == size.height(),
           "雷达窗口与滤波栅格不一致");
    ensure(!meta.contains("polarization") ||
               meta["polarization"] == o.productPol,
           "极化不一致");
    meta["polarization"] = o.productPol;
    freq = meta["frequency"].toString();
    ensure(freq == "A" || freq == "B", "频率组错误");
    meta["frequency"] = freq;
    meta["radarWindow"] = QJsonArray{window.at(0).toInt() + roi.x(),
                                     window.at(1).toInt() + roi.y(), w, h};
    prefix = "NISAR_" + freq + "_" + o.productPol + "_";
  }
  ensure(sensor == "ALOS1" || sensor == "NISAR" || sensor == "S1",
         "未知传感器");
  int tallest = 0;
  for (int cut : o.rowCuts) {
    ensure(sensor == "ALOS1" && cut > tallest && cut - tallest <= tile &&
               cut <= h,
           "分块行范围无效");
    tallest = cut;
  }
  ensure(o.rowCuts.empty() || tallest == h, "分块行未覆盖全景");
  const int nx = (w + tile - 1) / tile,
            ny = o.rowCuts.empty() ? (h + tile - 1) / tile
                                   : int(o.rowCuts.size()),
            n = nx * ny +
                3 * int(o.splitParents.size() + o.splitChildren.size());
  const bool irregular = !o.splitParents.empty();
  ensure(!irregular || (sensor == "ALOS1" && o.rowCuts.empty()),
         "非法二维分块");
  std::vector<QRect> layout;
  std::vector<int> parent;
  if (irregular) {
    int next = 0;
    for (int i = 0; i < nx * ny; ++i) {
      int x = i % nx, y = i / nx;
      bool split =
          next < int(o.splitParents.size()) && o.splitParents[next] == i;
      if (split)
        ++next;
      int m = split ? 2 : 1;
      int x0 = qint64(x) * w / nx, y0 = qint64(y) * h / ny;
      int dx = qint64(x + 1) * w / nx - x0, dy = qint64(y + 1) * h / ny - y0;
      ensure(dx >= m && dy >= m, "分块过小");
      for (int v = 0; v < m; v++)
        for (int u = 0; u < m; u++) {
          QRect sub(roi.x() + x0 + dx * u / m, roi.y() + y0 + dy * v / m,
                    dx * (u + 1) / m - dx * u / m,
                    dy * (v + 1) / m - dy * v / m);
          int div =
              split && std::find(o.splitChildren.begin(), o.splitChildren.end(),
                                 4 * i + 2 * v + u) != o.splitChildren.end()
                  ? 2
                  : 1;
          ensure(sub.width() >= div && sub.height() >= div, "子块过小");
          for (int a = 0; a < div; a++)
            for (int b = 0; b < div; b++) {
              int l = b * sub.width() / div, t = a * sub.height() / div;
              layout.emplace_back(sub.left() + l, sub.top() + t,
                                  (b + 1) * sub.width() / div - l,
                                  (a + 1) * sub.height() / div - t);
              parent.push_back(i);
            }
        }
    }
    ensure(int(layout.size()) == n, "二维分块索引无效");
  }
  ensure(n <= 4096, "分块过多，请增大分块");
  if (live) {
    QMutexLocker lock(&live->mutex);
    live->sensor = sensor;
    live->w = w;
    live->h = h;
    live->nx = nx;
    live->ny = (n + nx - 1) / nx;
    live->taskGrid = irregular;
    live->cells.fill(0, n);
    live->steps.fill(0, n);
    live->stage = "校验输入与断点";
  }
  sceneJobs::Cache cache(o, sensor, roi, tile, overlap, mapGrid, stop);
  std::unique_ptr<productdir::Run> owner;
  if (!alosReport) {
    owner.reset(new productdir::Run(
        o.output, sensor, "05_UNWRAP", o.source, {},
        freq.isEmpty() ? o.productPol : freq + "_" + o.productPol));
    ensure(owner->isValid(), "无法创建解缠成果目录");
  } else
    prefix.clear();
  QDir out(owner ? owner->path() : o.output);
  auto outputName = [&](QString key) {
    if (alosReport &&
        (key == "mask" || key == "reason" || key == "reliability"))
      key = "unw_" + key;
    return prefix + key + ".tif";
  };
  int scopedPixels = 0, scopedCells = 0, scopedResidues = 0;
  auto crop = [&](QString path, QRect r, std::vector<float> &a) -> QString {
    if (path.isEmpty())
      return {};
    auto src = openRaster(path, mapGrid);
    if (mapGrid) {
      double t[6];
      auto ref = openRaster(o.phase, true);
      ensure(ref->GetSpatialRef()->IsSame(src->GetSpatialRef()) &&
                 src->GetGeoTransform(t) == CE_None &&
                 std::equal(
                     t, t + 6, gt,
                     [](double a, double b) { return std::abs(a - b) < 1e-8; }),
             "地图格网不匹配 " + path);
    }
    auto b = src->GetRasterBand(1);
    ensure(src->GetRasterXSize() == size.width() &&
               src->GetRasterYSize() == size.height(),
           "雷达格网不一致 " + path);
    io(src, r, a, GF_Read);
    if (!(b->GetMaskFlags() & GMF_ALL_VALID)) {
      std::vector<unsigned char> m(a.size());
      ensure(b->GetMaskBand()->RasterIO(GF_Read, r.x(), r.y(), r.width(),
                                        r.height(), m.data(), r.width(),
                                        r.height(), GDT_Byte, 0, 0) == CE_None,
             "掩膜读取失败");
      for (size_t i = 0; i < a.size(); ++i)
        if (!m[i])
          a[i] = -9999;
    }
    for (auto &v : a)
      if (!std::isfinite(v))
        v = -9999;
    return path;
  };
  std::vector<Block> blocks(n);
  struct Info {
    QString skip;
    int kept = 0;
    qint64 peakBytes = 0;
    QJsonObject scope, componentStats;
    int rank = 0, excluded = 0;
    double cost = 0;
    bool reused = false;
    int retries = 0;
    qint64 totalMs = 0, solverMs = 0;
  };
  std::vector<Info> info(n);
  sceneJobs::Stats stats;
  auto coreAt = [&](int i) {
    if (irregular)
      return layout[i];
    int y = i / nx, x = i % nx;

    auto boundary = [](int index, int length, int count) {
      return int(qint64(index) * length / count);
    };
    int x0 = boundary(x, w, nx), x1 = boundary(x + 1, w, nx),
        y0 = boundary(y, h, ny), y1 = boundary(y + 1, h, ny);
    if (!o.rowCuts.empty()) {
      y0 = y ? o.rowCuts[y - 1] : 0;
      y1 = o.rowCuts[y];
    }
    return QRect(roi.x() + x0, roi.y() + y0, x1 - x0, y1 - y0);
  };
  std::vector<int> order;
  QElapsedTimer plan;
  plan.start();
  if (live && sensor == "ALOS1")
    live->label("预估分块残差与求解负载");
  for (int i = 0; i < n; ++i) {
    order.push_back(i);
    if (sensor != "ALOS1")
      continue;
    tick(0);
    // Include the preceding row/column so every 2x2 cell is counted once.
    QRect core = coreAt(i);
    QRect r = core.adjusted(-1, -1, 0, 0).intersected(roi);
    std::vector<float> ph, co, val;
    crop(o.phase, r, ph);
    crop(o.coherence, r, co);
    crop(o.validity, r, val);
    auto &s = info[i].scope;
    s = phaseScope::measure(
        ph.data(), co.data(), val.empty() ? nullptr : val.data(), r.width(),
        r.height(), o.threshold, core.translated(-r.topLeft()));
    // Prioritize many residues, with an extra penalty for dense residues.
    double residues = s["residues"].toDouble();
    if (alosReport) {
      info[i].cost =
          workScore(s["pixels"].toDouble(), s["cells"].toDouble(), residues);
      continue;
    }
    info[i].cost =
        s["pixels"].toDouble() +
        100 * residues * (1 + 50 * residues / std::max(1, s["cells"].toInt()));
  }
  std::stable_sort(order.begin(), order.end(),
                   [&](int a, int b) { return info[a].cost > info[b].cost; });
  for (int k = 0; k < n; ++k)
    info[order[k]].rank = k + 1;
  const auto planMs = plan.elapsed();
  auto solve = [&](int i, const std::atomic_bool &abort) {
    int y = i / nx, x = i % nx;
    QDir tmp(cache.root.filePath(QString("R%1_C%2")
                                     .arg(y + 1, 3, 10, QChar('0'))
                                     .arg(x + 1, 3, 10, QChar('0'))));
    ensure(!QFileInfo(tmp.path()).isSymLink(), "缓存路径异常");
    QRect core = coreAt(i);
    int pad = overlap;
    if (irregular && core.height() <= ((h + ny - 1) / ny + 1) / 2)
      pad = std::min(overlap, std::max(64, core.height() / 5));
    auto r = core.adjusted(-pad, -pad, pad, pad).intersected(roi);
    auto &block = blocks[i];
    block = {core, r, {}};
    auto marker = tmp.filePath("complete.json");
    auto old = stage::read(marker);
    if (cfg.resume && !old["files"].toObject().isEmpty() &&
        old["scope"].isObject() &&
        old["files"].toObject() ==
            sceneJobs::checks(tmp, o.diagnostics, abort)) {
      info[i].scope = old["scope"].toObject();
      info[i].componentStats = old["componentStats"].toObject();
      info[i].reused = true;
      block.base = tmp.path() + "/";
      return;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
      ensure(!abort && !stop, "已取消");
      ensure((!tmp.exists() || tmp.removeRecursively()) && tmp.mkpath("."),
             "无法准备分块目录 " + tmp.path());
      try {
        auto local = o;
        local.output = tmp.path();
        local.tileOnly = true;
        local.ownedCore = core.translated(-r.topLeft());
        local.absoluteComponents = sensor == "ALOS1";
        if (local.absoluteComponents)
          local.componentStats = &info[i].componentStats;
        qint64 last = 0;
        local.processMemory = [&](qint64 bytes, qint64 high) {
          stats.observe(last, bytes, high);
          info[i].peakBytes = std::max(info[i].peakBytes, high);
        };
        struct Reset {
          sceneJobs::Stats &s;
          qint64 &v;
          ~Reset() { s.observe(v, 0, 0); }
        } reset{stats, last};
        QElapsedTimer solver;
        local.progress = [&, attempt](int v) {
          if (v == 20)
            solver.start();
          if (v == 70 && solver.isValid())
            info[i].solverMs += solver.elapsed();
          if (live)
            live->set(i, attempt ? compute::Retry : compute::Running, v);
        };
        local.nativeRadar = true;
        {
          experiment::Tile data;
          data.w = r.width();
          data.h = r.height();
          auto &ph = data.phase, &co = data.coh, &val = data.valid,
               &water = data.water;
          local.phase = crop(o.phase, r, ph);
          local.coherence = crop(o.coherence, r, co);
          local.validity = crop(o.validity, r, val);
          local.water = crop(o.water, r, water);
          ensure(co.size() == ph.size(), "缺少相干性输入");
          if (sensor != "ALOS1")
            info[i].scope = phaseScope::measure(
                ph.data(), co.data(), val.empty() ? nullptr : val.data(),
                r.width(), r.height(), o.threshold,
                core.translated(-r.topLeft()));

          local.data = &data;
          experiment::produce(local, abort);
        }

        auto checks = sceneJobs::checks(tmp, o.diagnostics, abort);
        ensure(!checks.isEmpty(), "分块输出不完整");
        stage::save(marker, {{"componentStats", info[i].componentStats},
                             {"files", checks},
                             {"scope", info[i].scope}});
        block.base = tmp.path() + "/";
        return;
      } catch (const std::exception &e) {
        QString msg = QString::fromUtf8(e.what());
        if (msg == "Too few eligible pixels" ||
            msg.startsWith("No reliable components:")) {
          info[i].skip =
              msg.startsWith("Too few") ? "fewEligible" : "noReliableComponent";
          return;
        }
        if (attempt || abort || stop)
          throw;
        ++info[i].retries;
        if (live)
          live->set(i, compute::Retry);
      }
    }
  };
  if (live)
    live->label("分块解缠");
  auto worker = [&](int rank, const std::atomic_bool &abort) {
    const int i = order[rank];
    if (live)
      live->set(i, compute::Running);
    QElapsedTimer elapsed;
    elapsed.start();
    try {
      solve(i, abort);
      info[i].totalMs = elapsed.elapsed();
      if (live)
        live->set(i, info[i].reused ? compute::Reused
                     : blocks[i].base.isEmpty()
                         ? (info[i].skip == "noReliableComponent"
                                ? compute::NoComponent
                                : compute::Empty)
                         : compute::Done);
    } catch (...) {
      if (live)
        live->set(i, compute::Failed);
      throw;
    }
  };
  sceneJobs::run(n, o.parallelLimit,
                 (w + nx - 1) / nx + std::min(2, nx - 1) * overlap, stats,
                 worker, tick, stop,
                 (o.rowCuts.empty() ? (h + ny - 1) / ny : tile) +
                     std::min(2, ny - 1) * overlap);
  if (live) {
    live->target = 0;
    {
      QMutexLocker lock(&live->mutex);
      live->rss = 0;
      live->reason = "正在合并成果";
    }
    live->label("重叠区整周校正与连通域合并");
  }
  Graph graph;
  std::vector<Edge> edges;
  QJsonArray skipped;
  for (int i = 0; i < n; i++) {
    ensure(!stop, "已取消");
    int x = i % nx, y = i / nx;
    if (blocks[i].base.isEmpty())
      skipped.append(i);
    auto scope = info[i].scope;
    stats.reused += info[i].reused;
    stats.retries += info[i].retries;
    scopedPixels += scope["pixels"].toInt();
    scopedCells += scope["cells"].toInt();
    scopedResidues += scope["residues"].toInt();
    if (irregular) {
      auto a = layout[i];
      for (int j = 0; j < i; j++) {
        auto b = layout[j];
        bool vertical = b.right() + 1 == a.left() && b.top() <= a.bottom() &&
                        a.top() <= b.bottom();
        bool horizontal = b.bottom() + 1 == a.top() && b.left() <= a.right() &&
                          a.left() <= b.right();
        if (vertical || horizontal)
          compare(blocks, j, i, graph, edges, true);
      }
      continue;
    }
    if (x)
      compare(blocks, i - 1, i, graph, edges, sensor == "ALOS1");
    if (y)
      compare(blocks, i - nx, i, graph, edges, sensor == "ALOS1");
  }
  tick(81);
  std::stable_sort(edges.begin(), edges.end(),
                   [](const Edge &a, const Edge &b) {
                     return a.vote.priority() > b.vote.priority();
                   });
  QJsonArray seam, conflictDetails, weakDetails, tileBands;
  int reconciled = 0;
  int weak = 0, conflicts = 0;
  double disagreement = 0, samples = 0;
  std::vector<std::pair<int, unsigned>> labels(graph.ids.size());
  for (auto &p : graph.ids)
    labels[p.second] = p.first;
  for (auto &e : edges) {
    bool ok = e.vote.strong();
    bool linked = ok && graph.link(e.a, e.b, e.vote.cycles);
    int applied = e.vote.cycles;
    if (ok && !linked && sensor == "ALOS1") {
      auto expected = graph.nodes[e.b].delta - graph.nodes[e.a].delta;
      auto &v = e.vote;
      bool consistent = v.supportsPath(expected);
      int support = std::abs(expected) <= 100000000 ? v.bins[int(expected)] : 0;
      if (consistent) {
        applied = int(expected);
        linked = true;
        ++reconciled;
      }
      conflictDetails.append(QJsonObject{{"taskA", labels[e.a].first + 1},
                                         {"taskB", labels[e.b].first + 1},
                                         {"idA", double(labels[e.a].second)},
                                         {"idB", double(labels[e.b].second)},
                                         {"observed", v.cycles},
                                         {"path", double(expected)},
                                         {"pathVotes", support},
                                         {"samples", v.n},
                                         {"resolved", consistent}});
    }
    if (!ok && sensor == "ALOS1") {
      int a = labels[e.a].first, b = labels[e.b].first;
      auto r = blocks[a].extent.intersected(blocks[b].extent);
      weakDetails.append(QJsonObject{
          {"taskA", a + 1},
          {"taskB", b + 1},
          {"labelA", double(labels[e.a].second)},
          {"labelB", double(labels[e.b].second)},
          {"samples", e.vote.n},
          {"agree", e.vote.agree},
          {"reason", e.vote.n < 16 ? "fewSamples" : "mixedCycles"},
          {"intersection", QJsonArray{r.x(), r.y(), r.width(), r.height()}}});
    }
    weak += !ok;
    conflicts += ok && !linked;
    samples += e.vote.n;
    disagreement +=
        e.vote.n -
        (applied == e.vote.cycles ? e.vote.agree : e.vote.bins[applied]);
    if (seam.size() < 2048)
      seam.append(QJsonObject{{"a", labels[e.a].first},
                              {"b", labels[e.b].first},
                              {"componentA", double(labels[e.a].second)},
                              {"componentB", double(labels[e.b].second)},
                              {"samples", e.vote.n},
                              {"agree", applied == e.vote.cycles
                                            ? e.vote.agree
                                            : e.vote.bins[applied]},
                              {"cycles", applied},
                              {"accepted", linked}});
  }
  QJsonArray bands;
  auto band = [&](QString key, QString type, GDALDataType dt) {
    QString file = outputName(key);
    auto b = stage::band(file, o.productPol, type, w, h, key == "unw_phase");
    if (!freq.isEmpty())
      b["subSwath"] = freq;
    bands.append(b);
    auto dst = create(out.filePath(file), roi.size(), dt);
    if (mapGrid)
      ensure(dst->SetGeoTransform(gt) == CE_None &&
                 dst->SetProjection(wkt.constData()) == CE_None,
             "地图参考写入失败");
    return dst;
  };
  auto phase = band("unw_phase", "phase", GDT_Float32),
       cc = band("conncomp", "components", GDT_UInt32);
  auto mask = band("mask", "mask", GDT_Byte),
       grade = band("reliability", "grade", GDT_Byte),
       reason = band("reason", "reason", GDT_Byte);
  std::vector<std::pair<QString, DS>> extra;
  if (o.diagnostics)
    for (QString key : {"raw_unw_phase", "residue", "rewrap_error"})
      extra.emplace_back(
          key, band(key, key == "raw_unw_phase" ? "phase" : key, GDT_Float32));
  DS runtime(nullptr, GDALClose), domain(nullptr, GDALClose);
  int recovered = 0;
  if (alosReport && o.refineDomain) {
    runtime = create(out.filePath("tile_runtime.tif"), roi.size(), GDT_Float32);
    domain = create(out.filePath("domain_status.tif"), roi.size(), GDT_Byte);
  }
  std::map<int, unsigned> global;
  std::vector<int> areas(1);
  int kept = 0;
  double squares = 0;
  // Compare adjacent pixels on opposite sides of the retained tile cores.
  // Only compare within one merged component. A >pi step is a candidate,
  // not proof of an integer error in high-gradient terrain.
  struct Boundary {
    unsigned component = 0;
    float value = 0;
  };
  std::vector<Boundary> above(w), left(h);
  int adjacent = 0, separate = 0, jumps = 0;
  double maxStep = 0;
  QJsonArray jumpExamples;
  auto wrapped = openRaster(o.phase, mapGrid);
  int totalBin[8]{}, keptBin[8]{};
  float cuts[] = {.1f, .2f, .25f, .3f, .4f, .6f, .8f};
  int reasonCounts[7]{};
  for (int i = 0; i < n; ++i) {
    tick(82 + 17 * i / n);
    auto &b = blocks[i];
    auto r = b.core.translated(-roi.topLeft());
    auto p = b.read("unw_phase", b.core, -9999.f);
    auto c = b.read("conncomp", b.core, 0u);
    std::map<unsigned, std::pair<unsigned, qint64>> lookup;
    std::vector<float> src;
    io(wrapped, b.core, src, GF_Read);
    if (sensor == "ALOS1" && !o.coherence.isEmpty()) {
      std::vector<float> co;
      crop(o.coherence, b.core, co);
      int cnt[8]{}, out[8]{};
      for (size_t k = 0; k < src.size(); ++k)
        if (std::abs(src[k]) <= 3.141594 && co[k] >= 0 && co[k] <= 1) {
          int bin = std::upper_bound(cuts, cuts + 7, co[k]) - cuts;
          ++cnt[bin];
          ++totalBin[bin];
          if (c[k]) {
            ++out[bin];
            ++keptBin[bin];
          }
        }
      QJsonArray all, ret;
      for (int k = 0; k < 8; k++) {
        all.append(cnt[k]);
        ret.append(out[k]);
      }
      tileBands.append(
          QJsonObject{{"task", i + 1}, {"finite", all}, {"kept", ret}});
    }
    for (size_t j = 0; j < c.size(); ++j)
      if (c[j]) {
        auto &m = lookup[c[j]];
        if (!m.first) {
          int id = graph.id(i, c[j]), parent = graph.root(id);
          m.first =
              global.emplace(parent, unsigned(global.size() + 1)).first->second;
          m.second = graph.nodes[id].delta;
        }
        c[j] = m.first;
        if (areas.size() <= m.first)
          areas.resize(m.first + 1);
        ++areas[m.first];
        p[j] = float(double(p[j]) + tau * m.second);
        double err = std::remainder(double(p[j]) - src[j], tau);
        squares += err * err;
        ++info[i].kept;
        ++kept;
      }
    auto inspect = [&](Boundary before, int j, int x, int y, bool vertical) {
      if (!before.component || !c[j])
        return;
      if (before.component != c[j]) {
        ++separate;
        return;
      }
      ++adjacent;
      double step = double(p[j]) - before.value;
      maxStep = std::max(maxStep, std::abs(step));
      if (std::abs(step) <= tau * .5)
        return;
      ++jumps;
      if (jumpExamples.size() < 64)
        jumpExamples.append(QJsonObject{{"row", y},
                                        {"col", x},
                                        {"from", vertical ? "above" : "left"},
                                        {"step_rad", step},
                                        {"component", double(c[j])}});
    };
    for (int x = 0; x < r.width(); ++x) {
      if (r.y())
        inspect(above[r.x() + x], x, r.x() + x, r.y(), true);
      int last = (r.height() - 1) * r.width() + x;
      above[r.x() + x] = {c[last], p[last]};
    }
    for (int y = 0; y < r.height(); ++y) {
      if (r.x())
        inspect(left[r.y() + y], y * r.width(), r.x(), r.y() + y, false);
      int last = (y + 1) * r.width() - 1;
      left[r.y() + y] = {c[last], p[last]};
    }
    io(phase, r, p, GF_Write);
    io(cc, r, c, GF_Write);
    std::vector<unsigned char> skippedReason;
    if (sensor == "ALOS1" && b.base.isEmpty() && o.water.isEmpty() &&
        o.validity.isEmpty()) {
      std::vector<float> co;
      crop(o.coherence, b.core, co);
      skippedReason.resize(src.size());
      for (size_t j = 0; j < src.size(); j++) {
        bool valid = std::abs(src[j]) <= 3.141594 && co[j] >= 0 && co[j] <= 1;
        skippedReason[j] = !valid                              ? 1
                           : co[j] <= 0 || co[j] < o.threshold ? 4
                                                               : 5;
      }
    }
    std::vector<unsigned char> status;
    if (runtime) {
      std::vector<float> seconds(
          c.size(), info[i].reused ? -9999.f : float(info[i].solverMs * .001));
      io(runtime, r, seconds, GF_Write);
      status.resize(c.size());
    }
    auto copy = [&](QString key, DS &d) {
      auto v = b.read(key, b.core, static_cast<unsigned char>(0));
      if (!skippedReason.empty()) {
        if (key == "reason")
          v = skippedReason;
        if (key == "reliability")
          std::fill(v.begin(), v.end(), 1);
      }
      if (domain && key == "reliability")
        for (size_t k = 0; k < c.size(); k++) {
          if (v[k] & 128) {
            v[k] &= 127;
            status[k] = 2;
            ++recovered;
          } else if (c[k])
            status[k] = 1;
        }
      if (domain && key == "reason") {
        for (size_t k = 0; k < c.size(); k++)
          if (v[k] == 5)
            status[k] = 3;
        io(domain, r, status, GF_Write);
      }
      if (key == "reason")
        for (auto value : v)
          if (value < 7) {
            ++reasonCounts[value];
            info[i].excluded += value == 5;
          }
      io(d, r, v, GF_Write);
    };
    copy("mask", mask);
    copy("reliability", grade);
    copy("reason", reason);
    for (auto &e : extra) {
      auto a = b.read(e.first, b.core, -9999.f);
      if (e.first == "rewrap_error")
        for (size_t j = 0; j < a.size(); ++j)
          if (c[j])
            a[j] = float(std::remainder(double(p[j]) - src[j], tau));
      io(e.second, r, a, GF_Write);
    }
  }
  ensure(kept > 0, "没有可靠解缠像元，请检查相干阈值、选区和掩膜");
  for (auto d : {&phase, &cc, &mask, &grade, &reason})
    finish(*d);
  for (auto &d : extra)
    finish(d.second);
  QJsonObject qa{{"nisar", meta},
                 {"algorithm", "SNAPHU"},
                 {"costModel", "DEFO"},
                 {"looksAssumed", o.looks},
                 {"init", o.mcf ? "MCF" : "MST"},
                 {"width", w},
                 {"height", h},
                 {"filter", o.filterHistory},
                 {"minimumPixels", o.minimumPixels},
                 {"coherenceMin", o.threshold},
                 {"polarization", o.productPol},
                 {"output", prefix + "unw_phase.tif"},
                 {"unit", "rad"},
                 {"regions", int(global.size())},
                 {"kept", kept},
                 {"rewrapRmseRad", std::sqrt(squares / kept)},
                 {"tileCount", n},
                 {"tileColumns", nx},
                 {"tileRows", ny},
                 {"maxCore", tile},
                 {"halo", overlap},
                 {"skippedTiles", skipped},
                 {"weakPairs", weak},
                 {"cycleConflicts", conflicts},
                 {"cycleAudit", conflictDetails},
                 {"reconciledCycles", reconciled},
                 {"overlapSamples", samples},
                 {"overlapDisagreements", disagreement},
                 {"pairCount", int(edges.size())},
                 {"pairExamples", seam},
                 {"elapsedMs", double(timer.elapsed())}};
  qa["seamDiagnostics"] = QJsonObject{{"sameComponentEdges", adjacent},
                                      {"differentComponentEdges", separate},
                                      {"maxAbsStepRad", maxStep},
                                      {"overPiCandidates", jumps},
                                      {"examplesLocalZeroBased", jumpExamples}};
  qa["overlapRule"] =
      ">=16 pairs, >=80% within 0.05 rad of one integer cycle offset";
  qa["localInputWindow"] = QJsonArray{roi.x(), roi.y(), w, h};
  qa["mask"] = o.water;
  qa["diagnostics"] = o.diagnostics;
  QJsonArray hist;
  for (int count : reasonCounts)
    hist.append(count);
  qa["reasonCounts"] = hist;
  qa["gridCoverage"] = double(kept) / (double(w) * h);
  qa["belowThreshold"] = reasonCounts[4];
  int few = 0, none = 0;
  for (const auto &s : info) {
    few += s.skip == "fewEligible";
    none += s.skip == "noReliableComponent";
  }
  qa["fewEligibleTiles"] = few;
  qa["noComponentTiles"] = none;
  if (sensor == "ALOS1") {
    qa["componentPolicy"] =
        QString("min %1 eligible pixels, max %2 components per expanded tile")
            .arg(o.minimumPixels)
            .arg(o.maxComponents);
    qa["maxComponents"] = o.maxComponents;
    qa["planningMs"] = double(planMs);
    qa["invalidPixels"] = reasonCounts[1];
    qa["candidateRetention"] = double(kept) / (kept + reasonCounts[5]);
    int largest = *std::max_element(areas.begin(), areas.end());
    qa["largestRegionPixels"] = largest;
    qa["largestRegionShareOfKept"] = double(largest) / kept;
    QJsonArray counts;
    for (size_t k = 1; k < areas.size(); ++k)
      counts.append(areas[k]);
    qa["regionPixelsByIdFrom1"] = counts;
    int saturated = 0, truncated = 0, measured = 0;
    for (const auto &v : info) {
      saturated += v.componentStats["atLimit"].toBool();
      truncated += v.componentStats["truncatedRegions"].toInt();
      measured += v.componentStats.contains("formed");
    }
    int smallCore = 0, missingCore = 0, otherCore = 0;
    for (const auto &v : info) {
      smallCore += v.componentStats["smallCore"].toInt();
      missingCore += v.componentStats["unlabelledCore"].toInt();
      if (!v.componentStats.contains("unlabelledCore"))
        otherCore += v.excluded;
    }
    qa["smallCoreRemoved"] = smallCore;
    qa["solverUnlabelledCore"] = missingCore;
    qa["unclassifiedExcludedCore"] = otherCore;
    qa["exclusionCountsMatch"] =
        (smallCore + missingCore + otherCore == reasonCounts[5]);
    qa["atLimitTiles"] = saturated;
    qa["formationStatsTiles"] = measured;
    if (measured)
      qa["reportedTruncatedRegionsWithHalo"] = truncated;
  }

  qa["commonScope"] = QJsonObject{{"pixels", scopedPixels},
                                  {"cells", scopedCells},
                                  {"residues", scopedResidues},
                                  {"threshold", o.threshold},
                                  {"stage", "before water mask"}};
  qa["componentCount"] = int(global.size());
  qa["unprocessedPixels"] = reasonCounts[0];
  qa["waterPixels"] = reasonCounts[2];
  qa["unknownPixels"] = reasonCounts[3];
  qa["eligible"] = reasonCounts[5] + reasonCounts[6];
  qa["excludedPixels"] = reasonCounts[5];
  qa["snaphuPixels"] = kept;
  qa["snaphuCoverage"] =
      double(kept) / (reasonCounts[4] + reasonCounts[5] + kept);
  qa["coverageBasis"] = "valid land in processed tile cores";
  qa["sensor"] = sensor;
  if (freq.isEmpty())
    qa.remove("nisar");
  qa["radarLookup"] = mapGrid ? QString() : o.lookup;
  qa["snaphuRewrapRMSE"] = qa.value("rewrapRmseRad");
  QJsonArray timing;
  for (int i = 0; i < n; i++)
    timing.append(QJsonObject{
        {"taskIndex", i + 1},
        {"readPixels", blocks[i].extent.width() * blocks[i].extent.height()},
        {"coreX", blocks[i].core.x()},
        {"coreWidth", blocks[i].core.width()},
        {"row", (irregular ? parent[i] : i) / nx + 1},
        {"column", (irregular ? parent[i] : i) % nx + 1},
        {"coreY", blocks[i].core.y()},
        {"coreHeight", blocks[i].core.height()},
        {"totalMs", double(info[i].totalMs)},
        {"peakWorkingSetBytes", double(info[i].peakBytes)},
        {"solverStageMs", double(info[i].solverMs)},
        {"reused", info[i].reused},
        {"retries", info[i].retries},
        {"skipReason", info[i].skip},
        {"coreScope", info[i].scope},
        {"dispatchRank", info[i].rank},
        {"estimatedCost", info[i].cost},
        {"componentStatsWithHalo", info[i].componentStats},
        {"excludedCorePixels", info[i].excluded},
        {"kept", info[i].kept},
        {"empty", blocks[i].base.isEmpty()}});
  if (domain) {
    finish(domain);
    finish(runtime);
    qa["recoveredCore"] = recovered;
    qa["originalKept"] = kept - recovered;
    qa["domainLegend"] =
        "0 outside, 1 original, 2 supported single pass, 3 candidate excluded";
  }
  double sumSolve = 0;
  int measuredBlocks = 0;
  for (auto &v : info)
    if (!v.reused && v.solverMs > 0) {
      sumSolve += v.solverMs;
      ++measuredBlocks;
    }
  qa["sumSolveMs"] = sumSolve;
  qa["timedBlocks"] = measuredBlocks;
  qa["taskGridOnly"] = irregular;
  if (sensor == "ALOS1") {
    QJsonArray bins;
    for (int k = 0; k < 8; k++)
      bins.append(QJsonObject{{"lower", k ? double(cuts[k - 1]) : 0.},
                              {"finite", totalBin[k]},
                              {"kept", keptBin[k]}});
    qa["coherenceBins"] = bins;
    qa["tileBins"] = tileBands;
    qa["weakDiagnostics"] = weakDetails;
  }
  qa["tileTiming"] = timing;
  qa["dispatchChanges"] = stats.decisions;
  qa["workerLimit"] = stats.allowed;
  qa["peakSolverBytes"] = double(stats.peakBytes);
  qa["peakWorkers"] = stats.peak;
  qa["resumedTiles"] = stats.reused;
  qa["retries"] = stats.retries;
  if (alosReport) {
    *alosReport = qa;
    tick(100);
    if (cfg.clean)
      cache.root.removeRecursively();
    return out.filePath("unw_phase.tif");
  }
  stage::publish(out.path(), "unwrapped", "UnwrappedPhase", o.source, !mapGrid,
                 bands, qa);
  auto manifest = out.filePath("unwrapped.qsar");
  auto result = stage::read(manifest);
  if (!freq.isEmpty())
    result["nisar"] = meta;
  stage::save(manifest, result);
  tick(100);
  owner->setAutoRemove(false);
  if (cfg.clean)
    cache.root.removeRecursively();
  return manifest;
}
} // namespace sceneUnwrap
