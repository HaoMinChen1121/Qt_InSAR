#pragma once
#include <QRect>
#include <algorithm>
#include <vector>
#include <complex>

namespace sceneFilter {
using Z = std::complex<float>;
struct Input {
  std::vector<Z> raw;
  std::vector<float> coherence, validity;
};

// The traversal order matters because each decision reads adjacent samples.
inline void blendFine(const Input &d, const std::vector<Z> &fine, QRect r, QRect core,
                      std::vector<Z> &filtered, std::vector<float> &weight,
                      int &proposals, int &rollback) {
  const int w = r.width(), h = r.height();
  const auto &raw = d.raw;
  for (int i = w * h - 1; i >= 0; --i) {
    if (raw[i] == Z{})
      continue;
    weight[i] = 0;
    if (i < w || i % w == 0 || raw[i - 1] == Z{} || raw[i - w] == Z{} ||
        std::abs(fine[i]) <= 0 || std::abs(filtered[i]) <= 0)
      continue;
    auto coarse = filtered[i] / std::abs(filtered[i]),
         fineUnit = fine[i] / std::abs(fine[i]);
    if ((fineUnit * std::conj(coarse)).real() < .55f)
      continue;
    auto delta = [&](Z a) {
      float m = std::abs(a);
      return m > 0 ? std::abs(coarse - a / m) : 0.f;
    };
    float slope =
        std::max(delta(filtered[i - 1]), delta(filtered[i - w]));
    float mix = .65f * std::clamp((slope - .18f) * 1.5f, 0.f, 1.f) *
                std::clamp((d.coherence[i] - .3f) * 3.f, 0.f, 1.f);
    if (mix <= 0 || i >= w * (h - 1) || i % w == w - 1)
      continue;
    bool owned = core.contains(r.x() + i % w, r.y() + i / w);
    proposals += owned;
    // Evaluate local curvature on both axes. Do not introduce a branch
    // crossing on any incident edge, hence preserve all 2x2 windings.
    Z next = (1.f - mix) * coarse + mix * fineUnit;
    next /= std::abs(next);
    Z centre{};
    bool safe = true;
    for (int k : {1, w}) {
      Z a = filtered[i - k], b = filtered[i + k];
      if (std::abs(a) <= 0 || std::abs(b) <= 0) {
        safe = false;
        break;
      }
      a /= std::abs(a);
      b /= std::abs(b);
      centre += a + b;
      for (Z neighbor : {a, b}) {
        auto oldDiff = coarse * std::conj(neighbor),
             newDiff = next * std::conj(neighbor);
        if (oldDiff.real() < -.5f && newDiff.real() < -.5f &&
            oldDiff.imag() * newDiff.imag() <= 0)
          safe = false;
      }
    }
    if (!safe || ((next - coarse) * std::conj(centre)).real() <= 0) {
      rollback += owned;
      continue;
    }
    weight[i] = mix;
    filtered[i] = next;
  }
 }
} // namespace sceneFilter
