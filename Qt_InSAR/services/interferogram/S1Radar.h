#pragma once
#include "S1Grid.h"
#include <functional>
#include <QDebug>

namespace s1ifg {
using Progress=std::function<void(int,const QString&)>;
struct Cell {
    Z cross{};
    float p=0,q=0;
    int used=0,margin=0;
};
struct Sums {
    D cross{};
    double p=0,q=0;
    int used=0;
    void add(Z m,Z s,D rotation) {
        double a=std::norm(D(m)),b=std::norm(D(s));
        if(!(a>0 && b>0 && std::isfinite(a+b)))return;
        cross+=D(m)*std::conj(D(s))*rotation;p+=a;q+=b;++used;
    }
    double coherence() const {return p>0 && q>0 ? std::min(1.,std::abs(cross)/std::sqrt(p*q)) : 0.;}
};
// Model unwrapped path differences on a sparse grid. Correct the cross product
// before averaging, with the sign for M*conj(S). No empirical burst rotations.
struct Reference {
    const Grid& g;
    const Map& map;
    bool enabled,terrain;
    static constexpr int dx=32,dy=8;
    std::vector<double> top,bottom;
    int anchor=-1;
    double phase(const State& sat,double t,double r) const {
        Vec point{};
        double z=0;
        for(int k=0;k<(terrain?10:1);++k) {
            if(!ground(sat,r,z,point))return NAN;
            if(!terrain)break;
            double next=0;
            if(!map.sample(point,next))return NAN;
            if(std::abs(next-z)<1) break;
            if(k==9)return NAN; // Do not use unconverged terrain in a phase model.
            z=next;
        }
        double rs=0;
        check(g.slave.locate(point,t,rs),"Secondary orbit projection failed");
        return -2*tau*(rs-r)/g.lambda;
    }
    void knots(int y,std::vector<double>& dst) {
        State sat;
        const double t=g.seconds(y);
        check(g.master(t,sat),"Master orbit time outside coverage");
        dst.resize((g.w*g.rx+dx-1)/dx+1);
        for(size_t i=0;i<dst.size();++i)dst[i]=phase(sat,t,g.range(i*dx));
    }
    void prepare(int y) {
        if(!enabled)return;
        int a=y/dy*dy;
        if(a==anchor)return;
        if(anchor>=0 && a==anchor+dy)top.swap(bottom);else knots(a,top);
        knots(a+dy,bottom);anchor=a;
    }
    double value(int x,int y) const {
        if(!enabled)return 0;
        const int i=x/dx;
        double u=(x%dx)/double(dx),v=(y-anchor)/double(dy);
        return (1-v)*((1-u)*top[i]+u*top[i+1])+v*((1-u)*bottom[i]+u*bottom[i+1]);
    }
};
inline void read(GDALDataset* ds,int y,int w,int h,std::vector<Z>& data) {
    data.resize(size_t(w)*h);
    check(ds->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,h,data.data(),w,h,GDT_CFloat32,0,0)==CE_None,
          "SLC read failed");
}
inline void accumulate(const Scene& s,const Grid& g,const Map& map,bool flat,bool topo,
                       std::vector<Cell>& grid,const Progress& progress) {
    auto m=openRaster(s.master),d=openRaster(s.slave);
    const auto& a=s.xml;
    const int W=a.samplesPerBurst,L=a.linesPerBurst;
    for(auto* ds:{m.get(),d.get()})
        check(ds->GetRasterXSize()==W && ds->GetRasterYSize()==L*a.burstList.size() &&
              GDALDataTypeIsComplex(ds->GetRasterBand(1)->GetRasterDataType()),
              "SLC is not complex or does not match the master grid");
    Reference ref{g,map,flat,topo};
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
                    ref.prepare(y);
                    for(int x=lo;x<=hi;) {
                        // A unit phasor recurrence per linear segment.
                        int gx=s.x+x,n=std::min(hi-x+1,Reference::dx-gx%Reference::dx);
                        double p=ref.value(gx,y),q=ref.value(gx+n-1,y);
                        if(std::isfinite(p+q)) {
                            D rot=std::polar(1.,p),step=std::polar(1.,(q-p)/std::max(1,n-1));
                            for(int k=0;k<n;++k,rot*=step) {
                                int idx=j*W+x+k;
                                sums[(gx+k)/g.rx].add(master[idx],slave[idx],rot);
                            }
                        }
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
                        cell={Z(sum.cross),float(sum.p),float(sum.q),sum.used,margin};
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
    int valid=0;
    double mean=0;
    void compute(const Grid& g,const std::vector<Cell>& cells) {
        int n=g.w*g.h;
        ifg.resize(n);coh.assign(n,-9999);concentration=coh;
        for(int y=0;y<g.h;++y)for(int x=0;x<g.w;++x){
            int i=y*g.w+x;const auto& center=cells[i];
            if(!center.used)continue;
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
