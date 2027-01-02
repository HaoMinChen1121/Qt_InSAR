#pragma once
#include <cmath>
#include <vector>
#include <QVector>
namespace coherence {
inline void prefixSums(int w, int h, std::vector<double>& cRe, std::vector<double>& cIm, std::vector<double>& cMag, std::vector<double>& cVal) {
    // 2D cumsum (行前缀 + 列前缀)
    auto cumsum2d = [w, h](std::vector<double>& a) {
        for (int r = 0; r < h; ++r) {
            double run = 0;
            size_t base = static_cast<size_t>(r) * w;
            for (int c = 0; c < w; ++c) {
                run += a[base + c];
                a[base + c] = (r > 0 ? a[base - w + c] : 0.0) + run;
            }
        }
    };
    cumsum2d(cRe);
    cumsum2d(cIm);
    cumsum2d(cMag);
    cumsum2d(cVal);

}
inline void computeRow(int w, int h, const std::vector<double>& cRe, const std::vector<double>& cIm, const std::vector<double>& cMag, const std::vector<double>& cVal,
                       int r, int win, QVector<float> &rowCoh) {
        const int r0 = r - win / 2, r1 = r + win / 2;
        for (int c = 0; c < w; ++c) {
            const int c0 = c - win / 2, c1 = c + win / 2;
            float coh = 0.0f;
            if (r0 >= 0 && c0 >= 0 && r1 < h && c1 < w) {
                auto corner = [w, h](const std::vector<double>& a, int rr, int cc) {
                    if (rr < 0 || cc < 0) return 0.0;
                    return a[static_cast<size_t>(rr) * w + cc];
                };
                const double sRe = corner(cRe, r1, c1) - corner(cRe, r0 - 1, c1)
                                 - corner(cRe, r1, c0 - 1) + corner(cRe, r0 - 1, c0 - 1);
                const double sIm = corner(cIm, r1, c1) - corner(cIm, r0 - 1, c1)
                                 - corner(cIm, r1, c0 - 1) + corner(cIm, r0 - 1, c0 - 1);
                const double sMag = corner(cMag, r1, c1) - corner(cMag, r0 - 1, c1)
                                  - corner(cMag, r1, c0 - 1) + corner(cMag, r0 - 1, c0 - 1);
                const double sVal = corner(cVal, r1, c1) - corner(cVal, r0 - 1, c1)
                                  - corner(cVal, r1, c0 - 1) + corner(cVal, r0 - 1, c0 - 1);
                // 零填充守卫: 有效像素不足的窗 → coh=0 (防退化 coh=1)
                if (sVal >= win * win * 0.9 && sMag > 1e-9)
                    coh = static_cast<float>(std::sqrt(sRe * sRe + sIm * sIm) / sMag);
            }
            rowCoh[c] = coh;
        }
}
}
