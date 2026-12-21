// Integration of orbit timing and projection on known straight synthetic tracks.
// Like tops_fine, link this as a standalone test without SentinelDataReader.cpp.
#include "services/registration/PipelineContext.h"
#include "services/registration/steps/OrbitInitializer.h"
#include "services/registration/steps/CoarseCorrelator.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <QCoreApplication>
#include "services/registration/steps/PolynomialFitter.h"
#include <cassert>
#include <cstdlib>
#include <cmath>

bool SentinelDataReader::readWindow(int,int,int,int,std::complex<float>*) { std::abort(); }

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    RegistrationParams params;
    params.masterRangeSpacing=2;
    params.masterNearRange=850000;
    params.offsetPerBurst=18;
    PipelineContext ctx;
    ctx.params=&params;
    ctx.isTopsar=true;
    SarBandDescriptor m,s;
    ctx.masterBand=&m; ctx.slaveBand=&s;
    constexpr int N=9,L=1500,W=21512;
    ctx.data.masterWidth=ctx.data.slaveWidth=W;
    ctx.data.masterHeight=ctx.data.slaveHeight=N*L;
    ctx.data.linesPerBurst=m.linesPerBurst=s.linesPerBurst=L;
    ctx.data.burstCount=m.burstCount=s.burstCount=N;
    ctx.data.masterAzimuthFrequency=m.azimuthFrequency=s.azimuthFrequency=500;
    m.rangeSpacing=s.rangeSpacing=2;
    m.nearRange=s.nearRange=850000;
    const auto epoch=QDateTime::fromMSecsSinceEpoch(1637240000000LL,Qt::UTC);
    for (int t=-10;t<=40;t+=10) {
        OrbitStateVector v{};
        v.utcTime=epoch.addSecs(t);
        v.x=7078137; v.y=7500*t; v.vy=7500; v.relativeTime=t+10;
        params.masterOrbitVectors.append(v);
        v.utcTime=v.utcTime.addDays(12);
        v.y-=3; // 0.4 ms or 0.2 samples
        params.slaveOrbitVectors.append(v);
    }
    const int origin[]={1,1,1,0,0,1,2,1,1};
    for (int b=0;b<N;++b) {
        const int ms=2800*b;
        ctx.burstPairs.append({b,b,0,true});
        m.burstAzimuthAnxTimes.append(900+ms*0.001);
        s.burstAzimuthAnxTimes.append(900+(ms-2*origin[b])*0.001);
        BurstData master{},slave{};
        master.azimuthTime=epoch.addMSecs(ms);
        slave.azimuthTime=epoch.addDays(12).addMSecs(ms-2*origin[b]);
        master.subMsUs=0; slave.subMsUs=b==3 ? 800 : 0;
        m.burstAzimuthTimes.append(master.azimuthTime);
        s.burstAzimuthTimes.append(slave.azimuthTime);
        ctx.masterTiming.append(master); ctx.slaveTiming.append(slave);
    }
    assert(OrbitInitializer().execute(ctx));
    assert(CoarseCorrelator().execute(ctx));
    const auto geometry=ctx.qualityReport.azimuthGeometry;
    assert(geometry["mode"]=="ANX_COMMON" && geometry["support"].toInt()==8);
    assert(std::abs(geometry["commonPx"].toDouble()-0.2)<1e-5);
    assert(ctx.offsetPoints.size()==N*18);
    for (auto p:ctx.offsetPoints) {
        const int b=p.row/L;
        const auto& q=ctx.geometryAzimuth[b].coeffs;
        assert(std::abs(p.aziOff-origin[b]-0.2)<1e-5);
        assert(std::abs(q[0]+q[1]*p.row/(N*L)+q[2]*p.col/W-p.aziOff)<1e-8);
    }
    assert(PolynomialFitter().execute(ctx));
    assert(ctx.projected.size()==N && std::abs(ctx.projected[3].aziPoly.coeffs[0]-0.2)<1e-5);
    assert(ctx.closure(6,500,ctx.projected)["status"]=="OK");
    assert(std::abs(ctx.closure(3,500,ctx.projected)["maxAbsPx"].toDouble()-0.4)<1e-5);
    assert(ctx.closure(4,500,ctx.projected)["status"]=="CHECK_TIMING");
    ctx.slaveTiming.clear();
    assert(ctx.closure(3,500,ctx.projected)["status"]=="UNAVAILABLE");
    assert(CoarseCorrelator().execute(ctx));
    assert(ctx.qualityReport.azimuthGeometry["mode"]=="ANX_ONLY");
    for (auto p:ctx.offsetPoints) assert(std::abs(p.aziOff-origin[p.row/L])<1e-5);
}
