#pragma once
#include <algorithm>
#include <cmath>
namespace s1ifg {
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
}
