#pragma once
#include "S1Grid.h"
#include <functional>
#include <QDebug>

namespace s1ifg {
using Progress=std::function<void(int,const QString&)>;
struct Cell {
    Z cross{};
    float rawPhase=-9999,flatPhase=-9999;
    float p=0,q=0;
    int used=0,margin=0;
};
struct Sums {
    D cross{},raw{},flatRemoved{};
    double p=0,q=0;
    int used=0;
    void add(Z m,Z s,D rotation,D plane=1) {
        double a=std::norm(D(m)),b=std::norm(D(s));
        if(!(a>0 && b>0 && std::isfinite(a+b)))return;
        const D z=D(m)*std::conj(D(s));
        raw+=z;flatRemoved+=z*plane;cross+=z*rotation;p+=a;q+=b;++used;
    }
    double coherence() const {return p>0 && q>0 ? std::min(1.,std::abs(cross)/std::sqrt(p*q)) : 0.;}
};
// Solve h_DEM(P(z)) - z = 0. No extrapolation across DEM holes.
// Try damped fixed-point steps first, then bracket a continuous crossing.
enum Status {NoReference=0, FlatOnly=1, Direct=2, Bracketed=3, OutsideDem=4,
             NoIntersection=5, NoRoot=6, BadProjection=7};
template<class Sample>
inline Status solveHeight(Sample sample,double seed,double& z){
    double low=-500,high=9000;
    bool positive=false,negative=false;
    double prev=NAN;
    z=seed;
    for(int iter=0;iter<26;++iter){
        double target=0;
        Status state=sample(z,target);
        if(state!=Direct)return state;
        const double delta=target-z;
        if(std::abs(delta)<0.5)return positive && negative ? Bracketed : Direct;
        if(delta>0){positive=true;low=z;}
        else {negative=true;high=z;}
        if(positive && negative){
            // Safeguard the root even on steep slopes.
            z=(low+high)*.5;
        }else if(iter>=6){
            z=positive?9000:-500;
        }else{
            const double factor=iter && std::abs(delta)>0.8*std::abs(prev)?0.6:1.;
            z=std::clamp(z+factor*delta,low,high);
        }
        prev=delta;
    }
    return NoRoot;
}
struct Reference {
    const Grid& g;
    const Map& map;
    bool enabled,terrain;
    static constexpr int dx=32,dy=8;
    int w=0,h=0;
    std::vector<double> flat,topo;
    std::vector<unsigned char> status;
    qint64 counts[8]={},skipped=0,zeroSamples=0;
    Status knot(const State& sat,double t,double r,double& plane,double& relief,double& seed) const {
        Vec point{};
        if(!ground(sat,r,0,point))return NoIntersection;
        double rs=0;
        if(!g.slave.locate(point,t,rs))return BadProjection;
        plane=2*tau*(rs-r)/g.lambda;
        if(!terrain){relief=0;return FlatOnly;}
        auto evaluate=[&](double z,double& next)->Status{
            if(!ground(sat,r,z,point))return NoIntersection;
            return map.sample(point,next)?Direct:OutsideDem;
        };
        double z=0;
        Status result=solveHeight(evaluate,seed,z);
        if(result==OutsideDem && seed!=0)result=solveHeight(evaluate,0,z);
        if(result!=Direct && result!=Bracketed)return result;
        double demRange=0;
        if(!g.slave.locate(point,t,demRange))return BadProjection;
        // Both ground points have the same reference slant range.
        relief=2*tau*(demRange-rs)/g.lambda;
        seed=z;
        return result;
    }
    void build(const Progress& progress){
        if(!enabled)return;
        w=(g.w*g.rx+dx-1)/dx+1;h=(g.h*g.ay+dy-1)/dy+1;
        const size_t size=size_t(w)*h;
        flat.assign(size,NAN);topo.assign(size,NAN);status.resize(size);
        for(int j=0;j<h;++j){
            if(j%8==0)progress(j*100/h,"Orbit + DEM");
            double t=g.seconds(j*dy),seed=0;
            State sat;check(g.master(t,sat),"Reference knot outside master orbit");
            for(int i=0;i<w;++i){
                size_t k=size_t(j)*w+i;
                Status code=knot(sat,t,g.range(i*dx),flat[k],topo[k],seed);
                status[k]=code;++counts[code];
            }
        }
        check(counts[BadProjection]==0,"Secondary zero-Doppler projection failed");
    }
    double sample(const std::vector<double>& data,int x,int y) const {
        if(!enabled)return 0;
        const size_t i=size_t(y/dy)*w+x/dx;
        const double u=(x%dx)/double(dx),v=(y%dy)/double(dy);
        auto row=[&](size_t k){return u==0?data[k]:(1-u)*data[k]+u*data[k+1];};
        return v==0?row(i):(1-v)*row(i)+v*row(i+w);
    }
    double value(int x,int y) const {return -sample(flat,x,y)-sample(topo,x,y);}
};
inline void read(GDALDataset* ds,int y,int w,int h,std::vector<Z>& data) {
    data.resize(size_t(w)*h);
    check(ds->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,h,data.data(),w,h,GDT_CFloat32,0,0)==CE_None,
          "SLC read failed");
}
inline void accumulate(const Scene& s,const Grid& g,Reference& ref,
                       std::vector<Cell>& grid,const Progress& progress) {
    auto m=openRaster(s.master),d=openRaster(s.slave);
    const auto& a=s.xml;
    const int W=a.samplesPerBurst,L=a.linesPerBurst;
    for(auto* ds:{m.get(),d.get()})
        check(ds->GetRasterXSize()==W && ds->GetRasterYSize()==L*a.burstList.size() &&
              GDALDataTypeIsComplex(ds->GetRasterBand(1)->GetRasterDataType()),
              "SLC is not complex or does not match the master grid");

    std::vector<Z> master,slave;
    std::vector<Sums> sums(g.w);
    const int start=s.x/g.rx,end=(s.x+W-1)/g.rx;
    for(int b=0;b<a.burstList.size();++b) {
        const auto& burst=a.burstList[b];
        const int y0=s.y[b];
        // Read sequentially, without seeking back through compressed SAFE entries.
        for(int chunk=0;chunk<L;chunk+=128) {
            progress((b*L+chunk)*100/(L*a.burstList.size()),s.sw);
            const int h=std::min(128,L-chunk);
            read(m.get(),b*L+chunk,W,h,master);
            read(d.get(),b*L+chunk,W,h,slave);
            for(int j=0;j<h;++j) {
                int line=chunk+j,y=y0+line,gy=y/g.ay;
                int lo=burst.firstValidSample[line],hi=burst.lastValidSample[line];
                if(lo>=0 && hi>=lo && hi<W) {
                    for(int x=lo;x<=hi;) {
                        // A unit phasor recurrence per linear segment.
                        int gx=s.x+x,n=std::min(hi-x+1,Reference::dx-gx%Reference::dx);
                        double p=ref.value(gx,y),q=ref.value(gx+n-1,y);
                        if(std::isfinite(p+q)) {
                            D rot=std::polar(1.,p),step=std::polar(1.,(q-p)/std::max(1,n-1));
                            const double f=-ref.sample(ref.flat,gx,y);
                            D plane=std::polar(1.,f),planeStep=std::polar(1.,(-ref.sample(ref.flat,gx+n-1,y)-f)/std::max(1,n-1));
                            for(int k=0;k<n;++k,rot*=step,plane*=planeStep) {
                                int idx=j*W+x+k;
                                auto& bucket=sums[(gx+k)/g.rx];
                                const int before=bucket.used;
                                bucket.add(master[idx],slave[idx],rot,plane);
                                if(before==bucket.used)++ref.zeroSamples;
                            }
                        }else ref.skipped+=n;
                        x+=n;
                    }
                }
                if((y+1)%g.ay && line+1<L) continue;
                for(int gx=start;gx<=end;++gx) {
                    auto& sum=sums[gx];
                    auto& cell=grid[gy*g.w+gx];
                    // One observation per output cell. Prefer fuller support,
                    // then the interior of each burst and swath.
                    int x=gx*g.rx+g.rx/2-s.x;
                    int margin=std::min(2000,std::min(x,W-1-x))*2048+std::min(line,L-1-line);
                    if(sum.used*2>=g.rx*g.ay &&
                       (sum.used>cell.used || (sum.used==cell.used && margin>cell.margin))) {
                        cell={Z(sum.cross),sum.raw==D{}?-9999.f:float(std::arg(sum.raw)),
                              sum.flatRemoved==D{}?-9999.f:float(std::arg(sum.flatRemoved)),float(sum.p),float(sum.q),sum.used,margin};
                    }
                    sum={};
                }
            }
        }
    }
}
struct Products {
    std::vector<Z> ifg;
    std::vector<float> coh,concentration;
    int valid=0,accepted=0;
    double mean=0;
    void compute(const Grid& g,const std::vector<Cell>& cells) {
        int n=g.w*g.h;
        ifg.resize(n);coh.assign(n,-9999);concentration=coh;
        for(int y=0;y<g.h;++y)for(int x=0;x<g.w;++x){
            int i=y*g.w+x;const auto& center=cells[i];
            if(!center.used)continue;
            ++accepted;
            ifg[i]=center.cross/float(center.used);
            Sums sum;double mag=0;int support=0;
            for(int v=std::max(0,y-2);v<=std::min(g.h-1,y+2);++v)
                for(int u=std::max(0,x-2);u<=std::min(g.w-1,x+2);++u){
                    const auto& c=cells[v*g.w+u];
                    if(!c.used)continue;
                    sum.cross+=D(c.cross);sum.p+=c.p;sum.q+=c.q;mag+=std::abs(D(c.cross));++support;
                }
            if(support<13 || !(mag>0))continue;
            coh[i]=float(sum.coherence());
            concentration[i]=float(std::min(1.,std::abs(sum.cross)/mag));
            ++valid;mean+=coh[i];
        }
        check(valid>0,"No valid interferogram support. Check DEM and SLC overlap");
        mean/=valid;
    }
};
}
