#pragma once
#include "io/HDF5/NisarReader.h"
#include <QStringList>
namespace nisar68 {
// ISCE3 nisar/products/insar/{InSAR_L1_writer,GUNW_writer}.py:
// decimal subswath digits are inside the low byte, not separate nibbles.
// A mask alone cannot establish whether phase unwrapping succeeded.
struct ProductQuality {
  struct Edge {
    qint64 n = 0, outside = 0, finite = 0, pairs = 0;
    double sum = 0, dx = 0, dy = 0;
    void sample(bool out, float v, float left, float above) {
      ++n;
      outside += out;
      if (!(v >= 0 && v <= 1))
        return;
      ++finite;
      sum += v;
      if (left >= 0 && left <= 1 && above >= 0 && above <= 1) {
        ++pairs;
        dx += std::abs(v - left);
        dy += std::abs(v - above);
      }
    }
    double horizontal() const { return pairs ? dx / pairs : 0; }
    double vertical() const { return pairs ? dy / pairs : 0; }
    QJsonObject report() const {
      return {{"pixels", double(n)},
              {"outside_pixels", double(outside)},
              {"raw_coherence_pixels", double(finite)},
              {"raw_coherence_mean", finite ? QJsonValue(sum / finite)
                                            : QJsonValue(QJsonValue::Null)},
              {"gradient_pairs", double(pairs)},
              {"mean_abs_dx", horizontal()},
              {"mean_abs_dy", vertical()}};
    }
  };
  Reader &r;
  const int width, height;
  QString mask, valid;
  QStringList ranges;
  bool geo;
  qint64 covered = 0, validPhase = 0, fill = 0, badSub = 0, badRange = 0,
         partial = 0, refAnomaly = 0, secAnomaly = 0, water = 0, iono = 0,
         missingQ = 0, low = 0, badPhase = 0, badLabel = 0;
  qint64 swath[100] = {};
  Edge edge, inner;
  ProductQuality(Reader &reader, QString grid, QString base, QString layer,
                 int w, int h)
      : r(reader), width(w), height(h), geo(r.kind == "GUNW") {
    auto choose = [&](QString path) {
      if (!r.has(path))
        return QString();
      Reader::require(r.shape(path) == std::make_pair(h, w),
                      path + " 与相位格网不一致");
      return path;
    };
    mask = choose(base + "/mask");
    valid = choose(layer + "/validDataMask");
    if (!geo)
      for (auto group : {base, grid}) {
        for (int i = 1; i <= 9; ++i) {
          QString path = group + "/validSamplesSubSwath" + QString::number(i);
          if (!r.has(path))
            break;
          Reader::require(r.shape(path) == std::make_pair(h, 2),
                          path + " 行数或范围格式不匹配");
          ranges.append(path);
        }
        if (!ranges.isEmpty())
          break;
      }
  }
  void apply(int x, int y, int w, int h, std::vector<float> &p,
             std::vector<float> &q, std::vector<float> &c, double threshold,
             bool collect) {
    std::vector<quint32> m, v;
    if (!mask.isEmpty())
      m = r.readMask(mask, x, y, w, h);
    if (!valid.isEmpty())
      v = r.readMask(valid, x, y, w, h);
    std::vector<std::vector<float>> bounds;
    for (auto path : ranges) {
      auto a = r.read(path, 0, y, 2, h);
      for (int j = 0; j < h; ++j) {
        auto start = a[2 * j], end = a[2 * j + 1];
        if ((!std::isfinite(start) && !std::isfinite(end)) ||
            (start == -1 && end == -1))
          continue;
        Reader::require(start >= 0 && end >= start && end <= width &&
                            std::floor(start) == start &&
                            std::floor(end) == end,
                        path + " 距离向边界无效");
      }
      bounds.emplace_back(std::move(a));
    }
    // Compare the last 5% of radar range with the preceding 5%. Diagnostic
    // only. Compute gradients on raw coherence before overwriting the tile.
    int span = qMax(1, width / 20);
    for (int i = w * h - 1; i >= 0; --i) {
      const int col = x + i % w, j = i / w;
      const quint32 code = m.empty() ? 11 : m[i], digits = code & 255u;
      bool empty =
          digits == 255 || (!v.empty() && (v[i] == 255 || v[i] == 0xffffffffu));
      bool sub =
          digits < (geo ? 200u : 100u) && (digits / 10) % 10 && digits % 10;
      bool inRange = bounds.empty();
      for (const auto &a : bounds)
        if (col >= a[2 * j] && col < a[2 * j + 1]) {
          inRange = true;
          break;
        }
      bool focused = v.empty() || v[i] == 3;
      bool qOk = q[i] >= 0 && q[i] <= 1;
      bool inside = !empty && sub && inRange && focused;
      // Without geometry masks use finite, in-range coherence as a proxy.
      if (m.empty() && v.empty() && bounds.empty())
        inside = qOk;
      if (collect) {
        if (!geo && col >= width - 2 * span) {
          auto &band = col >= width - span ? edge : inner;
          band.sample(!inside, q[i], i % w ? q[i - 1] : NAN,
                      j ? q[i - w] : NAN);
        }
        if (empty)
          ++fill;
        else {
          badSub += !sub;
          badRange += !inRange;
          partial += !focused;
          refAnomaly += (code & 0xff0000u) != 0;
          secAnomaly += (code & 0xff00u) != 0;
          iono += (r.kind != "RIFG" && (code & 0x1000000u));
          water += geo && digits >= 100 && digits < 200;
          if (!m.empty() && sub)
            ++swath[digits % 100];
        }
        if (inside) {
          ++covered;
          if (!qOk)
            ++missingQ;
          else if (q[i] < threshold)
            ++low;
          else if (!std::isfinite(p[i]))
            ++badPhase;
          else if (!(c[i] > 0 && c[i] < 65535 && std::floor(c[i]) == c[i]))
            ++badLabel;
          else
            ++validPhase;
        }
      }
      if (!inside || !qOk)
        q[i] = NAN;
      if (!(q[i] >= threshold && std::isfinite(p[i]) && c[i] > 0 &&
            c[i] < 65535 && std::floor(c[i]) == c[i])) {
        p[i] = NAN;
        c[i] = 0;
      }
    }
  }
  QJsonObject report() const {
    QJsonObject pairs;
    for (int i = 0; i < 100; ++i)
      if (swath[i])
        pairs[QString::number(i)] = double(swath[i]);
    bool gradient = edge.pairs >= 64 && inner.pairs >= 64 &&
                    edge.vertical() > 0.03 &&
                    edge.vertical() > 3 * edge.horizontal() &&
                    edge.vertical() > 1.5 * inner.vertical();
    bool gap =
        edge.n && inner.n &&
        double(edge.outside) / edge.n > 0.5 + double(inner.outside) / inner.n;
    bool proxy = mask.isEmpty() && valid.isEmpty() && ranges.isEmpty();
    return {{"mask_path", mask},
            {"valid_mask_path", valid},
            {"range_paths", QJsonArray::fromStringList(ranges)},
            {"coverage_basis", proxy ? "coherence_proxy" : "available_masks"},
            {"coverage_pixels", double(covered)},
            {"grid_pixels", double(width) * height},
            {"phase_valid_pixels", double(validPhase)},
            {"valid_in_coverage_pct",
             covered ? QJsonValue(100. * validPhase / covered)
                     : QJsonValue(QJsonValue::Null)},
            {"mask_fill_pixels", double(fill)},
            {"invalid_subswath_pixels", double(badSub)},
            {"outside_ranges_pixels", double(badRange)},
            {"not_fully_focused_pixels", double(partial)},
            {"subswath_pairs", pairs},
            {"reference_anomaly_pixels", double(refAnomaly)},
            {"secondary_anomaly_pixels", double(secAnomaly)},
            {"water_pixels", double(water)},
            {"iono_interpolated_pixels", double(iono)},
            {"invalid_coherence_in_coverage", double(missingQ)},
            {"low_coherence_in_coverage", double(low)},
            {"invalid_phase_after_coherence", double(badPhase)},
            {"invalid_label_after_phase", double(badLabel)},
            {"right_edge",
             QJsonObject{{"applicable", !geo},
                         {"suspect", gradient || gap},
                         {"horizontal_streaks", gradient},
                         {"coverage_drop", gap},
                         {"span_columns", geo ? 0 : qMax(1, width / 20)},
                         {"last", edge.report()},
                         {"preceding", inner.report()}}}};
  }
};
} // namespace nisar68
