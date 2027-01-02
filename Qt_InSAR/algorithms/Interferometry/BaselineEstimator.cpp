#include "algorithms/Interferometry/BaselineEstimator.h"
#include "sensors/Sentinel1/TOPS/TopsGeometry.h"
#include <QtMath>
#include <QDebug>
#include <algorithm>

namespace sar {

static bool interpolateOrbit(const QList<OrbitStateVector>& orbit,double t,tops::State& out) {
    for(int i=1;i<orbit.size();++i) {
        const auto &u=orbit[i-1], &v=orbit[i];
        const double dt=v.relativeTime-u.relativeTime;
        if(!(dt>0 && t>=u.relativeTime && t<=v.relativeTime)) continue;
        out=tops::hermite({{u.x,u.y,u.z},{u.vx,u.vy,u.vz}},
                          {{v.x,v.y,v.z},{v.vx,v.vy,v.vz}},dt,(t-u.relativeTime)/dt);
        return true;
    }
    return false;
}

BaselineResult computeBaseline(
    const QList<OrbitStateVector>& masterOrbit,
    const QList<OrbitStateVector>& slaveOrbit,
    const QDateTime& masterTime,
    const QDateTime& slaveTime,
    double nearRange,
    double farRange)
{
    BaselineResult result;

    if (masterOrbit.size() < 2 || slaveOrbit.size() < 2)
        return result;

    // 时间基线 (天) — 绝对采集时间差
    if (!masterTime.isValid() || !slaveTime.isValid() || !masterOrbit.first().utcTime.isValid() ||
        !slaveOrbit.first().utcTime.isValid() || !(nearRange>0 && farRange>=nearRange)) return result;
    result.temporalBaseline = std::abs(masterTime.msecsTo(slaveTime)) / 86400000.0;

    // Reference point on WGS84 at mid-range. Solve the secondary
    // zero-Doppler time for this same point before projecting the baseline.
    const double range=0.5*(nearRange+farRange);
    auto epoch=[](const OrbitStateVector& first,const QDateTime& time){
        return first.relativeTime+first.utcTime.msecsTo(time)*.001-first.subMsUs*1e-6;
    };
    const double tm=epoch(masterOrbit.first(),masterTime);
    const double seed=epoch(slaveOrbit.first(),slaveTime);
    double ts=seed;
    tops::State m,s;
    tops::Vec point;
    double rs=0;
    if(!interpolateOrbit(masterOrbit,tm,m) || !tops::ground(m,range,0,point)
       || !tops::project(point,[&](double t,tops::State& state) {
            return interpolateOrbit(slaveOrbit,t,state);
          },ts,rs) || !interpolateOrbit(slaveOrbit,ts,s)) {
        qWarning()<<"[Baseline] no common zero-Doppler solution";
        return result;
    }
    const auto los=(point-m.pos)*(1/range);
    const auto axis=los.cross(m.vel);
    if(!(axis.norm()>0)) return result;
    const auto delta=s.pos-m.pos;
    result.length=delta.norm();
    result.slaveCorrectionSeconds=ts-seed;
    result.parBaseline=delta.dot(los);
    result.perpBaseline=delta.dot(axis)*(1/axis.norm());
    if(!std::isfinite(result.perpBaseline) || !std::isfinite(result.parBaseline)) return result;

    result.valid = true;

    return result;
}

} // namespace sar
