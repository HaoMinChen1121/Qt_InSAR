#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace tops {
struct Grid { int cols, rows; };
inline Grid grid(int requested) {
    requested=std::max(12,requested);
    const int cols=int(std::ceil(std::sqrt(2.0*requested)));
    return {cols,(requested+cols-1)/cols};
}
struct Observation { double shift, weight; double azimuth=0; };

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

// Unweighted location for equal votes, including even sample counts.
inline double midpointMedian(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(),v.end());
    return 0.5*(v[(v.size()-1)/2]+v[v.size()/2]);
}

struct Sample { double x,y; };
struct Trend {
    bool valid=false;
    double slope=0, intercept=0, mad=0, span=0;
    double at(double x) const { return intercept+slope*x; }
};

// Theil-Sen fit at the measured coordinates, retaining gaps in coverage.
inline Trend robustTrend(const std::vector<Sample>& points) {
    Trend fit;
    if (points.size()<3) return fit;
    std::vector<double> slopes,origins,residuals;
    double lo=points.front().x,hi=lo;
    for (size_t i=0;i<points.size();++i) {
        const auto& p=points[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return {};
        lo=std::min(lo,p.x); hi=std::max(hi,p.x);
        for (size_t j=0;j<i;++j) {
            const auto& q=points[j];
            if (p.x!=q.x) slopes.push_back((p.y-q.y)/(p.x-q.x));
        }
    }
    if (slopes.empty()) return fit;
    fit.slope=midpointMedian(slopes);
    for (auto p:points) origins.push_back(p.y-fit.slope*p.x);
    fit.intercept=midpointMedian(origins);
    for (auto p:points) residuals.push_back(std::abs(p.y-fit.at(p.x)));
    fit.mad=midpointMedian(residuals);
    fit.span=hi-lo;
    fit.valid=true;
    return fit;
}

struct CommonIntercept {
    double shift=0, mad=0;
    int valid=0, support=0;
    bool accepted=false;
};

// Each burst contributes one projection minus its own timing origin.
// Never fit away the integer differences between ANX start lines.
inline CommonIntercept commonIntercept(const std::vector<double>& changes) {
    CommonIntercept r;
    std::vector<double> good, distances, inliers;
    for (double d:changes)
        if (std::isfinite(d) && std::abs(d)<5) good.push_back(d);
    r.valid=int(good.size());
    const double centre=midpointMedian(good);
    for (double d:good) distances.push_back(std::abs(d-centre));
    r.mad=midpointMedian(distances);
    const double limit=std::clamp(4.5*r.mad,0.03,0.25);
    for (double d:good) if (std::abs(d-centre)<=limit) inliers.push_back(d);
    r.support=int(inliers.size());
    r.accepted=r.support*2>int(changes.size()) && r.support>=std::min(3,int(changes.size()));
    if (r.accepted) r.shift=midpointMedian(inliers);
    return r;
}

enum class SeamZone { Final, Estimate, Trial };
struct SeamWindow { int x,width; };
// Partition master-grid coordinates identically in Step 8 and Step 10.
inline SeamWindow seamWindow(int width,int bins,int index,SeamZone zone) {
    const int lo=index*width/bins, hi=(index+1)*width/bins;
    const int span=hi-lo, quarter=span/4;
    if (zone==SeamZone::Final) return {lo,std::min(256,quarter)};
    if (zone==SeamZone::Trial) {
        const int size=std::min(128,quarter);
        return {hi-(quarter+size)/2,size};
    }
    const int size=std::min(512,span/2);
    return {lo+(span-size)/2,size};
}

// Top of the earlier burst is rounded to an integer read row. Evaluate
// its complex interferogram at the residual lag to align ground times.
template<class Samples>
inline std::complex<double> aligned(const Samples& a,int i,int width,double fraction) {
    const std::complex<double> z=a[i];
    if(std::abs(fraction)<1e-9 || !std::norm(z)) return z;
    const int j=i+(fraction>0?width:-width);
    if(j<0 || j>=int(a.size()) || !std::norm(a[j])) return {};
    return z+(std::complex<double>(a[j])-z)*std::abs(fraction);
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

// Inverse of DerampCore's rotation at the fractional slave coordinate.
// y is local to the matched slave burst, never the global TIFF row.
struct CarrierColumn { double kt, dc, reference; };
struct BurstCarrier {
    int width=0, lines=0;
    double hz=0, kt=0, nearRange=0, spacing=0, annotation=0;
    const CarrierColumn* columns=nullptr;
    double phase(double x, double y) const {
        if(columns) {
            const int i=std::clamp(int(x),0,width-1);
            const auto value=[&](int col) {
                const auto& c=columns[col];
                const double t=y/hz, dt=t-c.reference;
                return -3.141592653589793*(c.kt*dt*dt+2*c.dc*t);
            };
            return value(i)+(x-i)*(value(std::min(i+1,width-1))-value(i));
        }
        if (kt==0 || !(hz>0)) return 0;
        const int start=int(x)/16*16;
        const double center=start+std::min(16,width-start)*0.5;
        const double t=(y-lines*0.5)/hz;
        return 3.141592653589793*t*t*rate(center,width,nearRange,spacing,kt,annotation);
    }
    std::complex<float> restore(std::complex<float> z,double x,double y) const {
        if (!columns && kt==0) return z;
        return z*std::complex<float>(std::polar(1.0,-phase(x,y)));
    }
};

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
    constexpr int Y=4;
    std::vector<double> scores;
    double best = -1;
    int bx = 0, by = 0;
    for (int dy = -Y; dy <= Y; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            double x=0, y=0, xx=0, yy=0, xy=0;
            int count=0;
            for (int r=Y; r<n-Y; ++r) for (int c=radius; c<n-radius; ++c) {
                const int i = r*n+c;
                const double u=a[i], v=b[i+dy*n+dx];
                if (!(u>0 && v>0)) continue;
                ++count; x+=u; y+=v; xx+=u*u; yy+=v*v; xy+=u*v;
            }
            const double vx=count*xx-x*x, vy=count*yy-y*y;
            double score = -1;
            if (count >= (n-2*Y)*(n-2*radius)/2 && vx>0 && vy>0)
                score = (count*xy-x*y)/std::sqrt(vx*vy);
            scores.push_back(score);
            if (score>best) { best=score; bx=dx; by=dy; }
        }
    }
    if (best < std::max(0.1,threshold) || std::abs(bx)==radius || std::abs(by)==Y) return {};
    const int stride=2*radius+1, k=(by+Y)*stride+bx+radius;
    for (int i=0; i<int(scores.size()); ++i)
        if ((std::abs(i%stride-radius-bx)>1 || std::abs(i/stride-Y-by)>1)
            && scores[i] > best*0.9) return {};
    const double l=scores[k-1], r=scores[k+1], curvature=2*best-l-r;
    if (curvature < 1e-6) return {};
    // Fit local gain, DC and fractional shift together. A three-point
    // parabola alone is biased towards integer lags for sharp speckle peaks.
    const auto refine = [&](double left, double right, double curve, int step) {
        double fraction=0.5*(right-left)/curve;
        const int direction=right>left ? 1 : -1;
        double x=0,y=0,z=0,xx=0,yy=0,xy=0,xz=0,yz=0,zz=0;
        int count=0;
        for (int row=Y;row<n-Y;++row) for (int col=radius;col<n-radius;++col) {
            const int i=row*n+col;
            const double u=a[i], v=a[i-direction*step], w=b[i+by*n+bx];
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
        return fraction;
    };
    const double up=scores[k-stride], down=scores[k+stride];
    const double curveY=2*best-up-down;
    if (curveY<1e-6) return {};
    return {bx+refine(l,r,curvature,1),best,by+refine(up,down,curveY,n)};
}
}
