#pragma once
#include "algorithms/Registration/TopsMath.h"
#include <QVector>
#include <complex>
#include <vector>
namespace esd {
using Complex = std::complex<double>;
using Window = QVector<std::complex<float>>;
// A trial never changes the registration model. Reuse the same original
// samples, horizontal sinc rows and validity mask for all vertical offsets.
using Lut = QVector<QVector<float>>;
using Looks = std::vector<QVector<Complex>>;
struct OverlapPatch {
    int b, first, second, h;
    double cycle, fraction;
};

struct Measurement {
    Complex sum{};
    double aa=0,dd=0;
    double coherence() const { return aa>0 && dd>0 ? std::abs(sum)/std::sqrt(aa*dd) : 0; }
    double phase() const { return std::arg(sum); }
};

inline bool accumulateLooks(const Looks& a,const Looks& d,const OverlapPatch& patch,tops::SeamWindow win,
                     std::vector<Measurement>& result,int& count) {
    result.assign(a.size(),Measurement{});
    std::vector<Complex> u(a.size());
    int available=0; count=0;
    for (int i=0;i<win.width*patch.h;++i) {
        bool valid=true;
        for (size_t j=0;j<a.size();++j) {
            u[j]=tops::aligned(a[j],i,win.width,patch.fraction);
            const double energy=std::norm(u[j])*std::norm(d[j][i]);
            if (!(energy>0 && std::isfinite(energy))) { valid=false; break; }
            if (!j) ++available;
        }
        if (!valid) continue;
        ++count;
        for (size_t j=0;j<a.size();++j) {
            auto& val=result[j];
            val.sum+=u[j]*std::conj(d[j][i]);
            val.aa+=std::norm(u[j]); val.dd+=std::norm(d[j][i]);
        }
    }
    return count>=128 && count*10>=9*available;
}

// Paired observations on the intersection of valid pixels, without selecting
// bins on the candidate's coherence. Trials cannot drop difficult locations.
}
