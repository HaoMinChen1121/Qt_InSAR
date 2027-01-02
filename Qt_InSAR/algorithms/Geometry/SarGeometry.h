#pragma once
#include "algorithms/Terrain/HeightSolver.h"
#include "sensors/Sentinel1/TOPS/TopsGeometry.h"

namespace s1ifg {
// Right-looking zero Doppler. ECEF metres, velocity m/s, ellipsoid heights m.
// A zero retry changes only the initial guess, never fills missing terrain.
template<class Sample>
inline Status solveGround(const tops::State& sat,double range,double seed,
                          tops::Vec& point,double& z,Sample sample){
    tops::Vec candidate{};
    double estimate=0;
    auto evaluate=[&](double height,double& next)->Status{
        if(!tops::ground(sat,range,height,candidate))return NoIntersection;
        return sample(candidate,next)&&std::isfinite(next)?Direct:OutsideDem;
    };
    auto state=solveHeight(evaluate,seed,estimate);
    if(state==OutsideDem && seed!=0)state=solveHeight(evaluate,0,estimate);
    if(state==Direct||state==Bracketed){point=candidate;z=estimate;}
    return state;
}
}
