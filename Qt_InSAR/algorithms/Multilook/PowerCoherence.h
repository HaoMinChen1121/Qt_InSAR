#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
#include <QtGlobal>
namespace multilook {
  // Retain the sufficient statistics, not the mean of normalized magnitudes.
  struct Cell {
    std::complex<double> z{};
    double a = 0, b = 0;
    int count = 0;
  };

inline void powerRow(const std::vector<Cell>& ring, int nx, int ny, int rx, int ay, int y,
                     bool baseline, double threshold, std::vector<float>& quality,
                     std::vector<float>& uncorrected, int& accepted, int& crossings,
                     int& oneAxis, int& axisCross, qint64& kept, double& coherenceSum) {
    for (int x = 0; x < nx; ++x) {
      uncorrected[x] = quality[x] = NAN;
      if (!ring[(y % 5) * nx + x].count)
        continue;
      Cell sum;
      int cells = 0;
      for (int yy = std::max(0, y - 1); yy <= std::min(ny - 1, y + 1); ++yy)
        for (int xx = std::max(0, x - 1); xx <= std::min(nx - 1, x + 1); ++xx) {
          const auto &v = ring[(yy % 5) * nx + xx];
          sum.z += v.z;
          sum.a += v.a;
          sum.b += v.b;
          sum.count += v.count;
          ++cells;
        }
      if (sum.count < 2 || 2 * sum.count < cells * rx * ay ||
          !(sum.a * sum.b > 0))
        continue;
      quality[x] =
          float(std::min(1., std::abs(sum.z) / std::sqrt(sum.a * sum.b)));
      uncorrected[x] = quality[x];
      // Fit slopes only to the outer perimeter, independently of the central
      // 3x3.
      if (baseline && x >= 2 && x + 2 < nx && y >= 2 && y + 2 < ny &&
          quality[x] >= .15f && quality[x] < .80f) {
        auto z = [&](int i, int j) {
          return ring[((y + j) % 5) * nx + x + i].z;
        };
        using C = std::complex<double>;
        C sx{}, sy{};
        auto unit = [](C a) {
          double m = std::abs(a);
          return m > 0 ? a / m : C{};
        };
        for (int b : {-2, 2})
          for (int a = -2; a < 2; ++a) {
            sx += unit(z(a + 1, b) * std::conj(z(a, b)));
            sy += unit(z(b, a + 1) * std::conj(z(b, a)));
          }
        // For single-axis compensation require agreement on opposite sides.
        bool both = std::min(std::abs(sx), std::abs(sy)) >= 5.6;
        if (!both) {
          bool horizontal = std::abs(sx) > std::abs(sy);
          C first{}, last{};
          for (int i = -2; i < 2; ++i) {
            auto edge = [&](int j) {
              return horizontal ? unit(z(i + 1, j) * std::conj(z(i, j)))
                                : unit(z(j, i + 1) * std::conj(z(j, i)));
            };
            first += edge(-2);
            last += edge(2);
          }
          if (std::min(std::abs(first), std::abs(last)) >= 3.0 &&
              std::abs(std::arg(first * std::conj(last))) < .45) {
            if (horizontal)
              sy = C(1);
            else
              sx = C(1);
          } else
            sx = sy = C(1);
        }
        if (std::hypot(std::arg(sx), std::arg(sy)) > .18) {
          C u = unit(sx), v = unit(sy), flat{};
          for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
              flat += z(i, j) *
                      (i < 0   ? u
                       : i > 0 ? std::conj(u)
                               : C(1)) *
                      (j < 0   ? v
                       : j > 0 ? std::conj(v)
                               : C(1));
          double corrected = std::abs(flat) / std::sqrt(sum.a * sum.b);
          if (corrected > quality[x] + .02) {
            quality[x] = float(
                std::min(corrected, double(quality[x]) + (both ? .12 : .06)));
            if (!both) {
              ++oneAxis;
              axisCross +=
                  uncorrected[x] < threshold && quality[x] >= threshold;
            }
            ++accepted;
            crossings += uncorrected[x] < threshold && quality[x] >= threshold;
          }
        }
      }
      ++kept;
      coherenceSum += quality[x];
    }
}
}
