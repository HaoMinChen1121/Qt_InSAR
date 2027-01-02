#pragma once
#include "io/HDF5/NisarReader.h"
#include <QJsonArray>
#include <QRect>
#include <algorithm>
#include <cmath>
#include <gdal_priv.h>
#include <map>
#include <memory>
#include <random>
#include <vector>

namespace nisar68 {
namespace ref12 {
constexpr double tau = 6.283185307179586;
struct Request {
  QString mode = "input";
  int label = 0;
  QVector<QRect> boxes;
  Request(QString text) {
    text = text.simplified().toLower();
    if (text.isEmpty())
      return;
    if (text == "auto" || text == "all") {
      mode = text;
      return;
    }
    auto number = [](QString s) {
      bool ok = false;
      int n = s.toInt(&ok);
      Reader::require(ok && n >= 0 && n < 100000000, "参考区参数须为非负整数");
      return n;
    };
    if (text.startsWith("cc ")) {
      mode = "cc";
      label = number(text.mid(3));
      Reader::require(label > 0 && label < 65535,
                      "连通域编号须在 1–65534 之间");
      return;
    }
    for (auto box : text.split(';')) {
      auto parts = box.simplified().split(' ');
      Reader::require(
          (parts.size() == 2 || parts.size() == 4) && boxes.size() < 64,
          "参考区请输入列 行 [宽 高]，多个区域用英文分号分隔，最多64区");
      QRect b(number(parts[0]), number(parts[1]),
              parts.size() == 4 ? number(parts[2]) : 1,
              parts.size() == 4 ? number(parts[3]) : 1);
      Reader::require(b.isValid(), "参考区宽高须大于零");
      boxes << b;
    }
    mode = boxes.size() > 1                 ? "union"
           : boxes[0].size() == QSize(1, 1) ? "point"
                                            : "rectangle";
  }
};
inline QJsonArray boxArray(QRect r) {
  return {r.x(), r.y(), r.width(), r.height()};
}
using Buffer = std::vector<float>;
using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
struct Candidate {
  int label = 0, n = 0;
  double q = 0, p = 0, p2 = 0, score = -1, sigma = 0;
  QRect box;
  void add(int id, float phase, float coh) {
    if (label && label != id)
      label = -1;
    else
      label = id;
    ++n;
    q += coh;
    p += phase;
    p2 += double(phase) * phase;
  }
  void consider(QRect rect, Candidate &best) {
    if (label <= 0 || n < 64 || n < 0.85 * rect.width() * rect.height() ||
        q / n < 0.7)
      return;
    sigma = std::sqrt(std::max(0., p2 / n - (p / n) * (p / n)));
    score = (q / n) / (1 + sigma);
    box = rect;
    if (score > best.score)
      best = *this;
  }
};
// Normal equations in centred pixel coordinates. Fit is diagnostic only.
struct Moments {
  double n = 0, x = 0, y = 0, z = 0, xx = 0, yy = 0, xy = 0, xz = 0, yz = 0,
         zz = 0;
  void add(double u, double v, double d) {
    // Online centred products avoid cancellation over large flat regions.
    ++n;
    const double du = u - x, dv = v - y, dd = d - z;
    x += du / n;
    y += dv / n;
    z += dd / n;
    xx += du * (u - x);
    yy += dv * (v - y);
    xy += du * (v - y);
    xz += du * (d - z);
    yz += dv * (d - z);
    zz += dd * (d - z);
  }
  QJsonObject fit(bool height) const {
    QJsonObject o{{"pixels", n}, {"available", false}};
    if (n < 4)
      return o;
    const double a = xx, b = xy, c = yy, m = xz, k = yz, t = zz;
    if (height) {
      if (a <= 0 || t <= 0)
        return o;
      o["pearson"] = std::clamp(m / std::sqrt(a * t), -1., 1.);
      o["mm_per_m"] = m / a;
    } else {
      double det = a * c - b * b;
      if (det <= 1e-10 * a * c)
        return o;
      double dx = (m * c - k * b) / det, dy = (k * a - m * b) / det;
      o["mm_per_col"] = dx;
      o["mm_per_row"] = dy;
      o["residual_rms_mm"] = std::sqrt(std::max(0., (t - dx * m - dy * k) / n));
    }
    o["available"] = true;
    return o;
  }
};
inline void process(QJsonObject &result, Request req, QString demPath) {
  auto check = Reader::require;
  const bool apply = req.mode != "input";
  const auto files = result["files"].toObject();
  if (!files.contains("los_mm")) {
    check(!apply && demPath.isEmpty(), "RIFG 不支持 LOS 参考基准及高程诊断");
    return;
  }
  const bool hasCC = files.contains("connected_components");
  check(!apply || hasCC, "缺少连通域，无法重设 LOS 基准");
  auto open = [&](QString path, bool update = false) {
    DS d(static_cast<GDALDataset *>(GDALOpen(path.toUtf8().constData(),
                                             update ? GA_Update : GA_ReadOnly)),
         GDALClose);
    check(d && d->GetRasterCount() > 0, "无法打开诊断栅格 " + path);
    return d;
  };
  auto phase = open(files["unwrapped_phase_rad"].toString());
  auto coh = open(files["coherence"].toString());
  DS labels(nullptr, GDALClose), dem(nullptr, GDALClose);
  if (hasCC)
    labels = open(files["connected_components"].toString());
  int w = phase->GetRasterXSize(), h = phase->GetRasterYSize();
  for (auto b : req.boxes)
    check(QRect(0, 0, w, h).contains(b), "参考区超出产品范围");
  double nd = NAN, scale = 1, offset = 0;
  std::vector<unsigned char> demMask;
  int hasND = 0;
  if (!demPath.isEmpty()) {
    check(result["mapped"].toBool(),
          "高程诊断仅支持与 GUNW 同格网的米制高程 DEM");
    dem = open(demPath);
    double g[6], s[6];
    check(dem->GetRasterXSize() == w && dem->GetRasterYSize() == h &&
              phase->GetSpatialRef() && dem->GetSpatialRef() &&
              phase->GetSpatialRef()->IsSame(dem->GetSpatialRef()) &&
              phase->GetGeoTransform(g) == CE_None &&
              dem->GetGeoTransform(s) == CE_None,
          "DEM 与 GUNW 格网或投影不一致");
    for (int j = 0; j < 6; ++j)
      check(std::abs(g[j] - s[j]) <= 1e-7, "DEM 与 GUNW 像元定位不同");
    auto band = dem->GetRasterBand(1);
    nd = band->GetNoDataValue(&hasND);
    const QString unit =
        QString::fromUtf8(band->GetUnitType()).trimmed().toLower();
    check(unit.isEmpty() ||
              QStringList{"m", "meter", "meters", "metre", "metres", "米"}
                  .contains(unit),
          "诊断 DEM 须以米为单位");
    scale = band->GetScale();
    offset = band->GetOffset();
    check(std::isfinite(scale) && std::isfinite(offset) && scale != 0,
          "DEM 高程比例或偏移无效");
  }
  double factor = result["wavelength_m"].toDouble() * 1000 *
                  result["sign"].toInt() / (2 * tau);
  check(std::isfinite(factor) && factor != 0, "LOS 换算系数无效");
  auto io = [&](DS &ds, int y, int rows, Buffer &v, GDALRWFlag rw = GF_Read) {
    v.resize(size_t(w) * rows);
    check(ds->GetRasterBand(1)->RasterIO(rw, 0, y, w, rows, v.data(), w, rows,
                                         GDT_Float32, 0, 0) == CE_None,
          "参考基准栅格读写失败");
  };
  struct Stats {
    qint64 n = 0;
    Candidate best;
    Moments plane, height;
  };
  std::map<int, Stats> stats;
  Buffer p, c, q, e, prev(w, NAN), prevC(w, 0);
  QJsonArray examples;
  double jumps = 0;
  // Only compare adjacent valid samples belonging to one component.
  for (int y = 0; y < h; y += 32) {
    int rows = std::min(32, h - y);
    io(phase, y, rows, p);
    io(coh, y, rows, q);
    if (labels)
      io(labels, y, rows, c);
    else
      c.assign(p.size(), 1);
    if (dem) {
      io(dem, y, rows, e);
      demMask.resize(e.size());
      auto mask = dem->GetRasterBand(1)->GetMaskBand();
      check(mask && mask->RasterIO(GF_Read, 0, y, w, rows, demMask.data(), w,
                                   rows, GDT_Byte, 0, 0) == CE_None,
            "DEM 掩膜读取失败");
    }
    std::vector<Candidate> cells((w + 31) / 32);
    for (int j = 0; j < rows; ++j)
      for (int x = 0; x < w; ++x) {
        size_t i = size_t(j) * w + x;
        float v = p[i];
        int id = int(c[i]);
        if (std::isfinite(v) && id > 0) {
          auto &st = stats[id];
          ++st.n;
          st.plane.add(x - w * .5, y + j - h * .5, v * factor);
          if (dem && demMask[i] && std::isfinite(e[i]) &&
              (!hasND || e[i] != float(nd)))
            st.height.add(e[i] * scale + offset, 0, v * factor);
          cells[x / 32].add(id, v, q[i]);
          auto edge = [&](float u, float other, bool vertical) {
            if (!hasCC || other != id || !std::isfinite(u))
              return;
            double d = double(v) - u, cycles = std::round(d / tau);
            if (!cycles || std::abs(d - cycles * tau) > 0.35)
              return;
            ++jumps;
            if (examples.size() < 64)
              examples.append(QJsonObject{{"col", x},
                                          {"row", y + j},
                                          {"from", vertical ? "above" : "left"},
                                          {"cycles", cycles},
                                          {"component", id}});
          };
          if (x)
            edge(p[i - 1], c[i - 1], false);
          edge(prev[x], prevC[x], true);
        }
        prev[x] = v;
        prevC[x] = c[i];
      }
    for (int x = 0; x < w; x += 32) {
      auto &cell = cells[x / 32];
      if (cell.label > 0)
        cell.consider(QRect(x, y, std::min(32, w - x), rows),
                      stats.at(cell.label).best);
    }
  }
  check(!stats.empty(), "无有效解缠相位");
  int mainId =
      std::max_element(stats.begin(), stats.end(), [](auto &a, auto &b) {
        return a.second.n < b.second.n;
      })->first;
  QJsonArray counts;
  if (hasCC)
    for (auto &it : stats)
      counts.append(
          QJsonObject{{"id", it.first}, {"pixels", double(it.second.n)}});
  QJsonObject diag{{"components", counts},
                   {"component_count", counts.size()},
                   {"jump_edge_count", jumps},
                   {"jump_examples", examples},
                   {"jump_test",
                    "same component, adjacent, nonzero 2pi multiple +/-0.35 "
                    "rad; candidates only, no correction"},
                   {"dem_m", demPath}};
  auto best = stats.at(mainId).best;
  if (hasCC && best.label) {
    diag["recommended_roi"] = boxArray(best.box);
    diag["recommended_component"] = mainId;
    diag["recommended_coherence"] = best.q / best.n;
    diag["recommended_sigma_rad"] = best.sigma;
  }
  result["reference_mode"] = req.mode;
  int selected = mainId;
  if (apply) {
    if (req.mode == "auto") {
      check(best.label > 0, "主连通域未找到高相干候选区，请手动选择");
      req.boxes << best.box;
    }
    if (req.label)
      selected = req.label;
    check(stats.count(selected) > 0, "指定连通域不存在");
    // A union is scanned once so overlaps never increase their weight.
    int id = req.boxes.isEmpty() ? selected : 0;
    QVector<qint64> hits(req.boxes.size());
    Buffer values;
    constexpr size_t cap = 4000000;
    qint64 n = 0;
    std::mt19937_64 rng(6812);
    for (int y = 0; y < h; y += 128) {
      int rows = std::min(128, h - y);
      io(phase, y, rows, p);
      io(labels, y, rows, c);
      for (size_t i = 0; i < p.size(); ++i) {
        if (!std::isfinite(p[i]) || c[i] <= 0)
          continue;
        if (!req.boxes.isEmpty()) {
          bool in = false;
          for (int k = 0; k < req.boxes.size(); ++k)
            if (req.boxes[k].contains(int(i % w), y + int(i / w))) {
              ++hits[k];
              in = true;
            }
          if (!in)
            continue;
          if (!id)
            id = int(c[i]);
          check(id == c[i], "参考区域跨越连通域，请在同一连通域内选区");
        }
        if (c[i] != id)
          continue;
        ++n;
        if (values.size() < cap)
          values.push_back(p[i]);
        else {
          auto k = rng() % quint64(n);
          if (k < cap)
            values[k] = p[i];
        }
      }
    }
    check(n > 0 && !hits.contains(0), "至少一个参考区缺少有效像元");
    selected = id;
    auto mid = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), mid, values.end());
    double median = *mid;
    if (values.size() % 2 == 0)
      median = (median + *std::max_element(values.begin(), mid)) / 2;
    QJsonArray boxes;
    for (auto rect : req.boxes)
      boxes.append(boxArray(rect));
    if (boxes.size() == 1)
      result["reference_roi"] = boxes[0];
    result["reference_rois"] = boxes;
    result["reference_component"] = selected;
    result["reference_pixels"] = double(n);
    result["reference_median_samples"] = int(values.size());
    result["reference_phase_rad"] = median;
    result["reference_mm"] = median * factor;
    result["los_valid_pixels"] = double(stats.at(selected).n);
    auto los = open(files["los_mm"].toString(), true);
    check(los->SetMetadataItem(
              "REFERENCE_PHASE_RAD",
              QByteArray::number(median, 'g', 17).constData()) == CE_None &&
              los->SetMetadataItem("REFERENCE_COMPONENT",
                                   QByteArray::number(selected).constData()) ==
                  CE_None,
          "写入参考区属性失败");
    for (int y = 0; y < h; y += 128) {
      int rows = std::min(128, h - y);
      io(phase, y, rows, p);
      io(labels, y, rows, c);
      for (size_t i = 0; i < p.size(); ++i)
        p[i] = c[i] == selected ? float((p[i] - median) * factor) : NAN;
      io(los, y, rows, p, GF_Write);
    }
    CPLErrorReset();
    los.reset();
    check(CPLGetLastErrorType() < CE_Failure, "关闭 LOS 失败");
  } else
    result["los_valid_pixels"] = result["valid_pixels"];
  diag["fit_component"] = hasCC ? selected : 0;
  diag["plane"] = stats.at(selected).plane.fit(false);
  diag["height"] = stats.at(selected).height.fit(true);
  result["diagnostics"] = diag;
}
} // namespace ref12
} // namespace nisar68
