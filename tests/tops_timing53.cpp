#include "algorithms/BaselineEstimator.h"
#include "services/registration/steps/TopsGeometry.h"
#include "services/registration/steps/TopsMath.h"
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include <cassert>
int main() {
    SlcAnnotationReader reader;
    assert(reader.openFromData("<burstList><burst><azimuthTime>2021-11-18T12:50:27.123456</azimuthTime></burst><burst><azimuthTime>2021-11-18T12:50:29.876001</azimuthTime></burst></burstList>"));
    auto times=reader.readBurstTiming();
    assert(times.size()==2 && times[0].azimuthTime.time().msec()==123);
    assert(times[0].subMsUs==456 && times[1].subMsUs==1);
    const tops::State ref{{7078137,0,0},{0,7500,0}};
    tops::Vec p;
    assert(tops::ground(ref,850000,0,p));
    auto normal=ref.vel.cross(p-ref.pos);
    const auto shift=normal*(42/normal.norm());
    QList<OrbitStateVector> m,s;
    for(int t:{-10,0,10}) {
        OrbitStateVector u{};
        u.relativeTime=t+10;u.x=ref.pos.x;u.y=t*7500;u.vy=7500;
        m.append(u);
        u.y+=3310.;u.x+=shift.x;u.z+=shift.z;
        s.append(u);
    }
    auto result=sar::computeBaseline(m,s,{},{},810000,890000);
    assert(result.valid && std::abs(result.perpBaseline-42)<1e-6 && std::abs(result.parBaseline)<1e-6);
    std::vector<std::complex<double>> z={1.,2.,3.};
    assert(tops::aligned(z,1,1,.25).real()==2.25);
    assert(tops::aligned(z,1,1,-.25).real()==1.75);
}
