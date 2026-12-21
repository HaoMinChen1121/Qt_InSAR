#include "../Qt_InSAR/services/registration/steps/TopsMath.h"
#include "../Qt_InSAR/services/registration/steps/TopsGeometry.h"
#include <cassert>
#include <iostream>
#include <random>

int main() {
    using namespace tops;
    // Replay V5.3 IW1 geometry diagnostics and test invalid/outlying bursts.
    auto common=commonIntercept({-0.118015,-0.114908,-0.106144,-0.111071,-0.117307,
                                -0.108602,-0.0998592,-0.106404,-0.112027});
    assert(common.accepted && common.support==9 && std::abs(common.shift+0.111071)<1e-9);
    common=commonIntercept({0.2,0.201,0.199,0.2,0.201,2.1,-4,8,NAN});
    assert(common.accepted && common.support==5 && std::abs(common.shift-0.2)<1e-9);
    assert(!commonIntercept({1,1.1,2,2.1,8}).accepted);
    assert(!commonIntercept({NAN,8,NAN}).accepted);
    auto drift=robustTrend({{1,0.01},{2,0.02},{4,-0.7},{6,0.06},{9,0.09}});
    assert(drift.valid && std::abs(drift.slope-0.01)<1e-9 && drift.span==8);
    assert(std::abs(drift.at(4)-0.04)<1e-9 && !robustTrend({{0,1},{1,2}}).valid);
    for (int width:{511,512,21512,24561,25425}) {
        const int bins=std::min(width/64,16);
        for (int j=0;j<bins;++j) {
            auto f=seamWindow(width,bins,j,SeamZone::Final);
            auto e=seamWindow(width,bins,j,SeamZone::Estimate);
            auto v=seamWindow(width,bins,j,SeamZone::Trial);
            assert(f.x+f.width<=e.x && e.x+e.width<=v.x && v.x+v.width<=(j+1)*width/bins);
        }
    }
    State master={{7078137,0,0},{0,7500,0}};
    Vec point{};
    assert(ground(master,850000,0,point));
    assert(point.z<0 && std::abs(point.y)<1e-7);
    assert(std::abs((point-master.pos).norm()-850000)<1e-6);
    Vec elevated{};
    assert(ground(master,850000,1800,elevated));
    assert(elevated.norm()>point.norm()+1700);
    assert(!ground(master,100000,0,elevated));
    State end={master.pos+master.vel*10,master.vel};
    double time=4, distance=0;
    assert(project(point,[&](double t,State& state) {
        state=hermite(master,end,10,(t-0.125)/10);
        return true;
    },time,distance));
    assert(std::abs(time-0.125)<1e-8 && std::abs(distance-850000)<1e-6);
    assert(overlap(1500,2.76,500)==120);
    assert(overlap(1500,3.1,500)==0);
    assert(overlap(1500,0,500)==0);
    assert(rate(500,1000,800000,2,-1450,-2100)==-1450);
    const double kt=-1450,hz=500,cycle=2.76;
    std::vector<Observation> estimates;
    for (int i=0;i<8;++i) {
        const double shift=0.02;
        auto chirp=[&](double t) {return std::polar(1.0,-3.141592653589793*kt*t*t);};
        auto ifg=[&](double t) {return chirp(t)*std::conj(chirp(t-shift/hz));};
        const double t=1.27+0.01*i;
        double phase=std::arg(ifg(t)*std::conj(ifg(t-cycle)));
        estimates.push_back({azShift(phase,-kt*cycle,hz),1});
    }
    estimates.push_back({-0.05,1});
    assert(std::abs(median(estimates)-0.02)<1e-10);
    constexpr int n=96;
    std::vector<std::complex<float>> a(n*n),b(n*n);
    std::mt19937 rng(1);
    for (auto& v:a) v={1.f+float(rng()%1000)/100,0};
    for (double shift:{-3.,0.,2.6,0.35,4.}) {
        std::fill(b.begin(),b.end(),0);
        for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
            const double source=x-shift;
            const int ix=int(std::floor(source));
            if (ix<0 || ix>=n-1) continue;
            const float f=float(source-ix);
            b[y*n+x]=a[y*n+ix]*(1-f)+a[y*n+ix+1]*f;
        }
        const auto peak=rangePeak(a.data(),b.data(),n,6,0.3);
        std::cout<<"range "<<shift<<" recovered "<<peak.shift<<" NCC "<<peak.weight<<'\n';
        assert(peak.weight>0.3 && std::abs(peak.shift-shift)<0.01);
    }
    for (double shift : {-2.25,-1.30,0.0,1.30,2.40}) {
        std::fill(b.begin(),b.end(),0);
        for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
            const double source=y-shift;
            const int iy=int(std::floor(source));
            if (iy<0 || iy>=n-1) continue;
            const float f=float(source-iy);
            b[y*n+x]=a[iy*n+x]*(1-f)+a[(iy+1)*n+x]*f;
        }
        const auto peak=rangePeak(a.data(),b.data(),n,6,0.3);
        std::cout<<"azimuth "<<shift<<" recovered "<<peak.azimuth<<" NCC "<<peak.weight<<'\n';
        assert(peak.weight>0.3 && std::abs(peak.azimuth-shift)<0.01);
    }
    std::fill(b.begin(),b.end(),1);
    assert(rangePeak(a.data(),b.data(),n,6,0.3).weight==0);
    for(auto& v:b) v={1.f+float(rng()%1000)/100,0};
    assert(rangePeak(a.data(),b.data(),n,6,0.3).weight==0);
    std::cout<<"TOPS regressions passed\n";
}
