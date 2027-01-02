#pragma once
#include <QtCore>
#include <complex>
#include <cmath>
#include <algorithm>

namespace compute {
// The CUDA helper accelerates phase extraction only. A failed pair is
// recomputed on CPU by SceneFilter, including the first output buffer.
class PhaseBackend {
public:
  using Kernel = int (*)(const void*, float*, int);
  using Z = std::complex<float>;
  explicit PhaseBackend(bool enabled, bool fullCheck, Kernel testKernel=nullptr)
      : requested(enabled), full(fullCheck) {
    if (!enabled) return;
    kernel=testKernel;
    if (!kernel) {
      library.setFileName(QCoreApplication::applicationDirPath()+"/QsarCuda.dll");
      kernel=reinterpret_cast<Kernel>(library.resolve("qsarAngles"));
      if (!kernel) failure="unavailable";
    }
  }
  bool extract(const Z* raw, const Z* filtered, float* before, float* after, int n) {
    if (!kernel || n<=0) return false;
    if (!kernel(raw,before,n) || !kernel(filtered,after,n)) return reject("kernel");
    // Include both boundaries and distribute probes across each tile.
    const int samples=full?n:std::min(512,n);
    for (int k=0;k<samples;++k) {
      const int i=int(qint64(k)*(n-1)/std::max(1,samples-1));
      if (!matches(raw[i],before[i]) || !matches(filtered[i],after[i]))
        return reject("phase_mismatch");
    }
    ++accepted;
    return true;
  }
  QJsonObject report() const {
    return {{"requested",requested?"CUDA":"CPU"},{"acceptedTiles",accepted},
            {"validation",full?"full":"sample"},{"validatedValues",double(checked)},
            {"maxAbsErrorRad",maxError},{"toleranceRad",tolerance},
            {"fallbackReason",failure}};
  }
private:
  bool reject(QString reason) {
    failure=reason; kernel=nullptr;
    qWarning()<<"CUDA phase fallback:"<<reason;
    return false;
  }
  bool matches(Z z,float output) {
    if (!std::isfinite(z.real()) || !std::isfinite(z.imag())) return false;
    ++checked;
    if (!std::isfinite(output)) return false;
    // Match the CPU branch cut as well as the phase angle.
    double diff=std::abs(double(output)-std::arg(z));
    maxError=std::max(maxError,diff);
    return diff<=tolerance;
  }
  static constexpr double tolerance=2e-6;
  QLibrary library;
  Kernel kernel=nullptr;
  bool requested,full;
  QString failure;
  int accepted=0;
  qint64 checked=0;
  double maxError=0;
};
}
