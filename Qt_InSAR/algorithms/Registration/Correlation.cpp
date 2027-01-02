#include "algorithms/Registration/Correlation.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <QDebug>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>

#if __has_include(<fftw3.h>)
  #define HAS_FFTW 1
  #include <fftw3.h>
#else
  #define HAS_FFTW 0
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int nextPow2(int n) { int p = 1; while (p < n) p <<= 1; return p; }
// ── Hamming 窗 ──
static void applyHammingWindow(std::complex<float>* data, int rows, int cols) {
    for (int r = 0; r < rows; ++r) {
        double wy = 0.54 - 0.46 * std::cos(2.0 * M_PI * r / (rows - 1));
        for (int c = 0; c < cols; ++c) {
            double wx = 0.54 - 0.46 * std::cos(2.0 * M_PI * c / (cols - 1));
            data[r * cols + c] *= (float)(wx * wy);
        }
    }
}

// ── FFTW3 thread_local plan cache (fftw3[threads], execute_dft零拷贝) ──
#if HAS_FFTW
struct FftwPlanEntry {
    int r, c; bool inv;
    fftwf_plan plan;
};

struct FftwPlanCache {
    QVector<FftwPlanEntry> entries;

    fftwf_plan get(int rows, int cols, bool inverse) const {
        for (const auto& e : entries)
            if (e.r == rows && e.c == cols && e.inv == inverse)
                return e.plan;
        return nullptr;
    }

    void put(int rows, int cols, bool inverse, fftwf_plan p) {
        entries.append({rows, cols, inverse, p});
    }

    ~FftwPlanCache() {
        for (auto& e : entries)
            if (e.plan) fftwf_destroy_plan(e.plan);
    }
};
static thread_local FftwPlanCache tlFftwCache;
static QMutex gFftwCreateLock;  // 仅序列化 plan 创建
static std::atomic<int> gFftwCallCount{0};

static bool fft2D(std::complex<float>* data, int rows, int cols, bool inverse) {
    int N = rows * cols;
    auto* cd = reinterpret_cast<fftwf_complex*>(data);

    fftwf_plan p = tlFftwCache.get(rows, cols, inverse);
    if (!p) {
        QMutexLocker lock(&gFftwCreateLock);
        p = tlFftwCache.get(rows, cols, inverse);  // double-check
        if (!p) {
            // MESURE需执行FFT测速 → 用临时buffer, 避免破坏调用者data
            fftwf_complex* tmp = fftwf_alloc_complex(N);
            if (!tmp) return false;
            int sign = inverse ? FFTW_BACKWARD : FFTW_FORWARD;
            p = fftwf_plan_dft_2d(rows, cols, tmp, tmp, sign, FFTW_MEASURE);
            fftwf_free(tmp);
            if (!p) return false;
            tlFftwCache.put(rows, cols, inverse, p);
        }
    }

    // execute_dft 直接操作 data buffer, 零拷贝
    fftwf_execute_dft(p, cd, cd);

    int callId = ++gFftwCallCount;
    if (callId <= 10 || callId % 50 == 0) {
        qDebug() << "[FFTW] call#" << callId << "|" << rows << "x" << cols
                 << (inverse ? "inv" : "fwd")
                 << "| thread" << (quintptr)QThread::currentThreadId() % 1000;
    }

    if (inverse) {
        float norm = 1.0f / N;
        for (int i = 0; i < N; ++i) data[i] *= norm;
    }
    return true;
}
#else
static bool fft2D(std::complex<float>* data, int rows, int cols, bool inverse) {
    Q_UNUSED(data); Q_UNUSED(rows); Q_UNUSED(cols); Q_UNUSED(inverse); return false;
}
#endif

// ── 表面解包公共逻辑: 循环相关 → 以 lag(0,0) 为中心的线性滞后表面 ──
static float unwrapSurface(const std::complex<float>* FA, int P, int Q,
                           float* correlationSurface, int rows, int cols)
{
    int outRows = 2 * rows - 1, outCols = 2 * cols - 1;
    float maxV = -1e9f;
    // 表面中心必须存 lag(0,0) (FA[0]):
    // 表面行 r 对应滞后 r-(rows-1), 负滞后映射到循环索引 P+lag
    for (int r = 0; r < outRows; ++r) {
        int srcR = (r < rows - 1) ? (P + r - rows + 1) : (r - rows + 1);
        for (int c = 0; c < outCols; ++c) {
            int srcC = (c < cols - 1) ? (Q + c - cols + 1) : (c - cols + 1);
            float v = FA[srcR * Q + srcC].real();
            correlationSurface[r * outCols + c] = v;
            if (v > maxV) maxV = v;
        }
    }
    return maxV;
}

// ── FFTW3 相位相关 (复数域 + Hamming窗 + 归一化互功率谱, 实验性) ──
float fftPhaseCorrelate(const std::complex<float>* a,
                        const std::complex<float>* b,
                        float* correlationSurface, int rows, int cols)
{
#if HAS_FFTW
    int P = nextPow2(2 * rows - 1), Q = nextPow2(2 * cols - 1), total = P * Q;

    auto* FA = reinterpret_cast<std::complex<float>*>(
        fftwf_malloc(total * sizeof(std::complex<float>)));
    auto* FB = reinterpret_cast<std::complex<float>*>(
        fftwf_malloc(total * sizeof(std::complex<float>)));
    if (!FA || !FB) {
        if (FA) fftwf_free(FA);
        if (FB) fftwf_free(FB);
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        return 0;
    }
    std::memset(FA, 0, total * sizeof(std::complex<float>));
    std::memset(FB, 0, total * sizeof(std::complex<float>));

    for (int r = 0; r < rows; ++r) {
        std::memcpy(FA + r * Q, a + r * cols, cols * sizeof(std::complex<float>));
        std::memcpy(FB + r * Q, b + r * cols, cols * sizeof(std::complex<float>));
    }
    applyHammingWindow(FA, rows, cols);
    applyHammingWindow(FB, rows, cols);

    if (!fft2D(FA, P, Q, false) || !fft2D(FB, P, Q, false)) {
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        fftwf_free(FA); fftwf_free(FB);
        return 0;
    }

    // 互功率谱归一化: R = F_A · conj(F_B) / (|F_A · conj(F_B)| + eps)
    for (int i = 0; i < total; ++i) {
        auto cross = FA[i] * std::conj(FB[i]);
        FA[i] = cross / (std::abs(cross) + 1e-6f);
    }

    if (!fft2D(FA, P, Q, true)) {
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        fftwf_free(FA); fftwf_free(FB);
        return 0;
    }

    float maxV = unwrapSurface(FA, P, Q, correlationSurface, rows, cols);
    fftwf_free(FA); fftwf_free(FB);
    return maxV;
#else
    static bool warned = false;
    if (!warned) {
        warned = true;
        qWarning() << "fftPhaseCorrelate: FFTW3 not available — correlation disabled";
    }
    Q_UNUSED(a); Q_UNUSED(b);
    std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
    return 0;
#endif
}

// ── 引擎分派 ──
float correlateSurface(const std::complex<float>* a,
                       const std::complex<float>* b,
                       float* correlationSurface,
                       int rows, int cols,
                       CorrelationMethod method)
{
    switch (method) {
    case CorrelationMethod::FFT_PHASE:
        return fftPhaseCorrelate(a, b, correlationSurface, rows, cols);
    case CorrelationMethod::NCC:
    case CorrelationMethod::FFT_AMPLITUDE:
    default:
        return fftAmpCorrelate(a, b, correlationSurface, rows, cols);
    }
}

// ── FFTW3 幅度域互相关 (幅度提取 + Hamming窗 + 互相关, 不归一化) ──
float fftAmpCorrelate(const std::complex<float>* a,
                      const std::complex<float>* b,
                      float* correlationSurface, int rows, int cols)
{
#if HAS_FFTW
    int N = rows * cols;
    std::vector<std::complex<float>> ampA(N), ampB(N);
    for (int i = 0; i < N; ++i) {
        ampA[i] = {std::abs(a[i]), 0};
        ampB[i] = {std::abs(b[i]), 0};
    }

    int P = nextPow2(2 * rows - 1), Q = nextPow2(2 * cols - 1), total = P * Q;
    // fftwf_malloc 保证 SIMD 对齐, 与 FFTW_MEASURE 建 plan 时的对齐一致,
    // 否则 execute 时 FFTW 检测到未对齐会静默回退标量路径
    auto* FA = reinterpret_cast<std::complex<float>*>(
        fftwf_malloc(total * sizeof(std::complex<float>)));
    auto* FB = reinterpret_cast<std::complex<float>*>(
        fftwf_malloc(total * sizeof(std::complex<float>)));
    if (!FA || !FB) {
        if (FA) fftwf_free(FA);
        if (FB) fftwf_free(FB);
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        return 0;
    }
    std::memset(FA, 0, total * sizeof(std::complex<float>));
    std::memset(FB, 0, total * sizeof(std::complex<float>));

    for (int r = 0; r < rows; ++r) {
        std::memcpy(FA + r * Q, ampA.data() + r * cols, cols * sizeof(std::complex<float>));
        std::memcpy(FB + r * Q, ampB.data() + r * cols, cols * sizeof(std::complex<float>));
    }
    applyHammingWindow(FA, rows, cols);
    applyHammingWindow(FB, rows, cols);

    if (!fft2D(FA, P, Q, false) || !fft2D(FB, P, Q, false)) {
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        fftwf_free(FA); fftwf_free(FB);
        return 0;
    }

    for (int i = 0; i < total; ++i)
        FA[i] = FA[i] * std::conj(FB[i]);

    if (!fft2D(FA, P, Q, true)) {
        std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
        fftwf_free(FA); fftwf_free(FB);
        return 0;
    }

    float maxV = unwrapSurface(FA, P, Q, correlationSurface, rows, cols);
    fftwf_free(FA); fftwf_free(FB);
    return maxV;
#else
    static bool warned = false;
    if (!warned) {
        warned = true;
        qWarning() << "fftAmpCorrelate: FFTW3 not available — correlation disabled, offsets fall back to orbit/init values";
    }
    Q_UNUSED(a); Q_UNUSED(b);
    std::fill(correlationSurface, correlationSurface + (2*rows-1)*(2*cols-1), 0);
    return 0;
#endif
}

// ── 亚像素峰值定位 ──
void findPeakSubpixel(const float* surface, int outRows, int outCols,
                      double& subDx, double& subDy)
{
    int pc = outCols / 2, pr = outRows / 2;
    float maxV = surface[pr * outCols + pc];
    for (int r = 0; r < outRows; ++r)
        for (int c = 0; c < outCols; ++c)
            if (surface[r * outCols + c] > maxV)
                { maxV = surface[r * outCols + c]; pr = r; pc = c; }

    double dC = 0, dR = 0;
    if (pc > 0 && pc < outCols - 1) {
        float f0 = surface[pr * outCols + pc];
        float fm = surface[pr * outCols + (pc-1)];
        float fp = surface[pr * outCols + (pc+1)];
        dC = (double)(fp - fm) / (2.0 * (2.0 * f0 - fm - fp) + 1e-10);
    }
    if (pr > 0 && pr < outRows - 1) {
        float f0 = surface[pr * outCols + pc];
        float fm = surface[(pr-1) * outCols + pc];
        float fp = surface[(pr+1) * outCols + pc];
        dR = (double)(fp - fm) / (2.0 * (2.0 * f0 - fm - fp) + 1e-10);
    }
    subDx = (pc + dC) - outCols / 2;
    subDy = (pr + dR) - outRows / 2;
}

// ── 空间域 NCC (幅度域, 粗配准用) ──
double nccCorrelate(const QVector<std::complex<float>>& masterWin,
                    const QVector<std::complex<float>>& slaveWin,
                    int winW, int winH, int searchW, int searchH,
                    int& bestDx, int& bestDy, double& subDx, double& subDy)
{
    QVector<double> mAmp(winW * winH); double mMagSum = 0;
    for (int i = 0; i < winW * winH; ++i) {
        mAmp[i] = std::abs(masterWin[i]);
        mMagSum += mAmp[i] * mAmp[i];
    }
    double mMagNorm = std::sqrt(std::max(1e-15, mMagSum));
    int sr = (searchH - winH)/2, sc = (searchW - winW)/2;
    if (sr < 0) sr = 0; if (sc < 0) sc = 0;

    QVector<double> corrMap((sr*2+1)*(sc*2+1));
    bestDx = bestDy = 0; double bestNcc = -1;
    for (int dy = -sr; dy <= sr; ++dy) {
        for (int dx = -sc; dx <= sc; ++dx) {
            int ox = sc+dx, oy = sr+dy;
            double cross = 0, sMagSum = 0;
            for (int y = 0; y < winH; ++y)
                for (int x = 0; x < winW; ++x) {
                    double sv = std::abs(slaveWin[(oy+y)*searchW + (ox+x)]);
                    cross += mAmp[y*winW+x] * sv; sMagSum += sv*sv;
                }
            double ncc = cross / (mMagNorm * std::sqrt(std::max(1e-15, sMagSum)));
            corrMap[(dy+sr)*(sc*2+1)+(dx+sc)] = ncc;
            if (ncc > bestNcc) { bestNcc = ncc; bestDx = dx; bestDy = dy; }
        }
    }
    int cs = sc*2+1, rs = sr*2+1, pc = bestDx+sc, pr = bestDy+sr;
    if (pc>0 && pc<cs-1 && pr>0 && pr<rs-1) {
        auto v = [&](int c, int r) { return corrMap[r*cs + c]; };
        double f00=v(pc,pr), fm1=v(pc-1,pr), fp1=v(pc+1,pr), f0m1=v(pc,pr-1), f0p1=v(pc,pr+1);
        double dC=2*(2*f00-fm1-fp1), dR=2*(2*f00-f0m1-f0p1);
        subDx = pc + (dC!=0 ? (fp1-fm1)/dC : 0) - sc;
        subDy = pr + (dR!=0 ? (f0p1-f0m1)/dR : 0) - sr;
    } else { subDx = bestDx; subDy = bestDy; }
    return bestNcc;
}

// Local inverse DFT peak of conj(master) * slave. Linearize only inside
// the central pixel selected independently by ZNCC.
bool refineTopsDft(const std::complex<float>* a,const std::complex<float>* b,
                   int n,double& dx,double& dy,const char** reason) {
    auto reject=[&](const char* why){ if(reason) *reason=why; return false; };
#if HAS_FFTW
    if(n<32 || std::abs(dx)>0.5 || std::abs(dy)>0.5) return reject("boundary");
    using F=std::complex<float>;
    const int size=n*n;
    auto release=[](F* p){ fftwf_free(p); };
    std::unique_ptr<F,decltype(release)> u(static_cast<F*>(fftwf_malloc(size*sizeof(F))),release);
    std::unique_ptr<F,decltype(release)> v(static_cast<F*>(fftwf_malloc(size*sizeof(F))),release);
    if(!u || !v) return reject("allocation");
    QVector<char> mask(size);
    int valid=0;
    for(int i=0;i<size;++i) {
        const float ma=std::abs(a[i]),mb=std::abs(b[i]);
        mask[i]=(ma>0 && mb>0 && std::isfinite(ma) && std::isfinite(mb));
        valid+=mask[i];
    }
    // Suppress sparse holes in both demeaned patches. Reject missing swaths.
    if(valid<0.98*size) return reject("coverage");
    for(int side=0;side<2;++side) {
        F* z=side?v.get():u.get();
        double sum=0;
        for(int i=0;i<size;++i) {
            if(!mask[i]) { z[i]=0; continue; }
            const float amp=std::abs(side?b[i]:a[i]);

            sum+=amp;
            z[i]=amp;
        }
        for(int i=0;i<size;++i) if(mask[i]) z[i]-=float(sum/valid);
        applyHammingWindow(z,n,n);
        if(!fft2D(z,n,n,false)) return reject("fft");
    }
    QVector<double> freq(n);
    for(int i=0;i<n;++i) freq[i]=2*M_PI*(i<=n/2?i:i-n)/n;
    double x=dx,y=dy;
    for(int pass=0;pass<4;++pass) {
        double gx=0,gy=0,hxx=0,hxy=0,hyy=0;
        for(int j=0;j<n;++j) for(int i=0;i<n;++i) {
            if(2*i==n || 2*j==n) continue;
            const int k=j*n+i;
            const double p=freq[i],q=freq[j];
            auto z=std::complex<double>(std::conj(u.get()[k])*v.get()[k])*std::polar(1.,x*p+y*q);
            gx-=p*z.imag(); gy-=q*z.imag();
            hxx+=p*p*z.real(); hxy+=p*q*z.real(); hyy+=q*q*z.real();
        }
        const double det=hxx*hyy-hxy*hxy;
        if(!(hxx>0 && det>1e-8*hxx*hxx)) return reject("curvature");
        const double sx=(gx*hyy-gy*hxy)/det,sy=(gy*hxx-gx*hxy)/det;
        x+=sx; y+=sy;
        if(!(std::abs(x-dx)<0.05 && std::abs(y-dy)<0.05 && std::abs(x)<=0.5 && std::abs(y)<=0.5)) return reject("disagreement");
        if(std::hypot(sx,sy)<1e-5) { dx=x;dy=y;return true; }
    }
    return reject("convergence");
#else
    Q_UNUSED(a); Q_UNUSED(b); Q_UNUSED(n); Q_UNUSED(dx); Q_UNUSED(dy);
    return reject("unavailable");
#endif
}
