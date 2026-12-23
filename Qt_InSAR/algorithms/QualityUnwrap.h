#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <vector>

namespace unwrap {
using Progress=std::function<void(int)>;
struct Result {
    int eligible=0,regions=0,kept=0,reference=-1,conflicts=0,edges=0;
    double referencePhase=0,rewrapRmse=0;
    int secondLargest=0;
    std::vector<int> components;
    std::vector<unsigned char> mask;
    std::vector<float> residual;
    std::vector<int> rightCycles,downCycles;
};

// Signed mismatch on an oriented edge. A nonzero value is a candidate,
// also possible on a genuine steep gradient or a branch cut.
inline int edgeCycles(double delta,double wrappedDelta){
    const double tau=2*std::acos(-1.);
    return int(std::round((delta-std::remainder(wrappedDelta,tau))/tau));
}

// Kruskal maximum spanning forest on 4-neighbours. Node::d is the
// integer cycle offset relative to the parent. Roots store negative size.
inline Result solve(std::vector<float>& q,const std::vector<float>& w,int cols,int rows,
                    int minimum,const Progress& progress){
    if(cols<=0 || rows<=0 || 1LL*cols*rows>100000000 || q.size()!=size_t(cols)*rows ||
       w.size()!=q.size() || minimum<1)throw std::runtime_error("Invalid unwrap dimensions");
    const int n=cols*rows;
    const double tau=2*std::acos(-1.);
    struct Node{int p=-1,d=0;};
    std::vector<Node> t(n);
    std::vector<std::vector<int>> buckets(4096);
    Result r;
    for(int i=0;i<n;++i){
        if(i%262144==0)progress(10+int(20.*i/n));
        if(!(w[i]>0))continue;
        ++r.eligible;
        for(int a:{0,1}){
            int j=i+(a?cols:1);
            if(j>=n||(!a&&j%cols==0)||!(w[j]>0))continue;
            const auto grad=std::abs(std::remainder(q[i]-q[j],tau));
            buckets[int(4095*std::min({1.f,w[i],w[j]})/(1+grad))].push_back(2*i+a);
        }
    }
    auto find=[&](int i,int& d){
        d=0;
        while(t[i].p>=0){d+=t[i].d;i=t[i].p;}
        return i;
    };
    for(int k=4095;k>=0;--k){
        if(k%128==0)progress(30+(4095-k)/100);
        for(int e:buckets[k]){
            int i=e/2,j=i+((e&1)?cols:1),u,v;
            int a=find(i,u),b=find(j,v);
            if(a==b)continue;
            int diff=int(std::round((q[i]-q[j])/tau))+u-v;
            if(t[a].p>t[b].p){std::swap(a,b);diff=-diff;}
            t[a].p+=t[b].p;t[b]={a,diff};
        }
    }
    buckets.clear();
    int root=-1;
    for(int i=0;i<n;++i)if(w[i]>0 && t[i].p<0){
        ++r.regions;
        if(-t[i].p>r.kept){root=i;r.kept=-t[i].p;}
    }
    if(r.kept<minimum)throw std::runtime_error("No sufficiently large connected region");
    progress(75);
    r.mask.resize(n);
    r.components.resize(n);
    r.components[root]=1;
    int label=1;
    for(int i=0;i<n;++i)if(w[i]>0 && t[i].p<0 && i!=root){
        r.components[i]=++label;
        r.secondLargest=std::max(r.secondLargest,-t[i].p);
    }
    double best=-1;
    int anchor=0;
    for(int i=0;i<n;++i){
        int d;
        if(!(w[i]>0))continue;
        const int id=find(i,d);
        r.components[i]=r.components[id];
        if(id!=root)continue;
        r.mask[i]=1;
        const double x=(i%cols+.5)/cols-.5,y=(i/cols+.5)/rows-.5;
        const double score=w[i]/(1+x*x+y*y);
        if(score>best){best=score;r.reference=i;anchor=d;r.referencePhase=q[i];}
    }
    r.residual.assign(n,-9999);
    r.rightCycles.assign(n,-2147483647);
    r.downCycles.assign(n,-2147483647);
    for(int i=0;i<n;++i){
        if(!r.mask[i]){q[i]=-9999;continue;}
        int d;find(i,d);
        for(int a:{0,1}){
            int j=i+(a?cols:1);
            if(j>=n||(!a&&j%cols==0)||!r.mask[j])continue;
            int v;find(j,v);
            ++r.edges;
            const double dw=double(q[j])-q[i];
            (a?r.downCycles:r.rightCycles)[i]=edgeCycles(dw+tau*(v-d),dw);
            if(std::abs(q[j]-q[i]+tau*(v-d))>tau/2+1e-6)++r.conflicts;
        }
        double wrapped=q[i];
        q[i]=float(wrapped+tau*(d-anchor)-r.referencePhase);
        const double error=std::remainder(q[i]+r.referencePhase-wrapped,tau);
        r.residual[i]=float(error);
        r.rewrapRmse+=error*error;
    }
    r.rewrapRmse=std::sqrt(r.rewrapRmse/r.kept);
    progress(90);
    return r;
}
}
