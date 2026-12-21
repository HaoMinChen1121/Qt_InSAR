#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace tops {
struct Observation { double shift, weight; };

// Weighted median limits the influence of isolated bright targets and bad seams.
inline double median(std::vector<Observation> v) {
    std::sort(v.begin(), v.end(), [](Observation a, Observation b) { return a.shift < b.shift; });
    double total = 0, sum = 0;
    for (auto p : v) total += p.weight;
    for (auto p : v) {
        sum += p.weight;
        if (2 * sum >= total) return p.shift;
    }
    return 0;
}

inline int overlap(int lines, double cycle, double hz) {
    const double n = cycle * hz;
    if (!(n > 0 && n < lines)) return 0;
    return lines - int(std::round(n));
}

inline double rate(double x, int width, double nearRange, double spacing,
                   double kt, double annotation) {
    if (nearRange <= 0 || spacing <= 0) return kt;
    const double ratio = (nearRange + width * 0.5 * spacing) / (nearRange + x * spacing);
    return kt + (annotation != 0 ? annotation : kt) * (ratio - 1);
}

// Master * conj(slave), forward burst * conj(backward burst).
inline double azShift(double phase, double separation, double hz) {
    return phase * hz / (6.283185307179586 * separation);
}

// Search integer residuals in the actual slave window. Same support for all lags.
// A positive lag means sampling the slave farther to the right.
inline Observation rangePeak(const std::complex<float>* m, const std::complex<float>* s,
                             int n, int radius, double threshold) {
    if (n < 2 * radius + 12 || radius < 2) return {};
    std::vector<double> a(n*n), b(n*n);
    for (int i = 0; i < n*n; ++i) { a[i] = std::abs(m[i]); b[i] = std::abs(s[i]); }
    std::vector<double> scores;
    double best = -1;
    int bx = 0, by = 0;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            double x=0, y=0, xx=0, yy=0, xy=0;
            int count=0;
            for (int r=2; r<n-2; ++r) for (int c=radius; c<n-radius; ++c) {
                const int i = r*n+c;
                const double u=a[i], v=b[i+dy*n+dx];
                if (!(u>0 && v>0)) continue;
                ++count; x+=u; y+=v; xx+=u*u; yy+=v*v; xy+=u*v;
            }
            const double vx=count*xx-x*x, vy=count*yy-y*y;
            double score = -1;
            if (count >= (n-4)*(n-2*radius)/2 && vx>0 && vy>0)
                score = (count*xy-x*y)/std::sqrt(vx*vy);
            scores.push_back(score);
            if (score>best) { best=score; bx=dx; by=dy; }
        }
    }
    if (best < std::max(0.1,threshold) || std::abs(bx)==radius || std::abs(by)==2) return {};
    const int stride=2*radius+1, k=(by+2)*stride+bx+radius;
    for (int i=0; i<int(scores.size()); ++i)
        if ((std::abs(i%stride-radius-bx)>1 || std::abs(i/stride-2-by)>1)
            && scores[i] > best*0.9) return {};
    const double l=scores[k-1], r=scores[k+1], curvature=2*best-l-r;
    if (curvature < 1e-6) return {};
    // Fit local gain, DC and fractional shift together. A three-point
    // parabola alone is biased towards integer lags for sharp speckle peaks.
    double fraction=0.5*(r-l)/curvature;
    const int direction=r>l ? 1 : -1;
    double x=0,y=0,z=0,xx=0,yy=0,xy=0,xz=0,yz=0,zz=0;
    int count=0;
    for (int row=2;row<n-2;++row) for (int col=radius;col<n-radius;++col) {
        const int i=row*n+col;
        const double u=a[i], v=a[i-direction], w=b[i+by*n+bx];
        if (!(u>0 && v>0 && w>0)) continue;
        ++count;
        x+=u; y+=v; z+=w; xx+=u*u; yy+=v*v; zz+=w*w;
        xy+=u*v; xz+=u*w; yz+=v*w;
    }
    if (count>=64) {
        xx-=x*x/count; yy-=y*y/count; zz-=z*z/count;
        xy-=x*y/count; xz-=x*z/count; yz-=y*z/count;
        const double det=xx*yy-xy*xy;
        if (det>1e-8*xx*yy && zz>0) {
            const double g0=(xz*yy-yz*xy)/det, g1=(yz*xx-xz*xy)/det;
            const double explained=(g0*xz+g1*yz)/zz;
            if (g0>0 && g1>=0 && g1<=g0 && explained>0.75)
                fraction=direction*g1/(g0+g1);
        }
    }
    return {bx+fraction,best};
}
}
