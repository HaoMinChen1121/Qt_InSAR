// Standalone synthetic cache fixture. Link FineCorrelator, Correlation and
// GdalSlcReader, excluding SentinelDataReader.cpp.
#include "services/registration/PipelineContext.h"
#include "services/registration/steps/FineCorrelator.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <QCoreApplication>
#include <cassert>
#include <cstdint>
#include <cmath>
constexpr int L=256;
static const SentinelDataReader* slave;
static bool split;
SentinelDataReader::~SentinelDataReader()=default;
static float texture(int x,int y) {
    uint32_t h=uint32_t(y)*2048+x;
    h=(h^(h>>16))*0x7feb352dU;
    h=(h^(h>>15))*0x846ca68bU;
    return 1.f+float(h&1023)/256;
}
bool SentinelDataReader::readWindow(int x,int y,int w,int h,std::complex<float>* out) {
    double shift=0;
    if (this==slave) shift=split ? 4+(y/L%3-1)*1.3 : 5.3;
    for (int r=0;r<h;++r) for (int c=0;c<w;++c) {
        const double row=y+r-shift;
        const int base=int(std::floor(row));
        const float f=float(row-base);
        out[r*w+c]=texture(x+c,base)*(1-f)+texture(x+c,base+1)*f;
    }
    return true;
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    SentinelDataReader a,b;
    slave=&b;
    RegistrationStrategy strategy;
    strategy.useFine=true;
    RegistrationParams params;
    params.fineWindowSize=96;
    SarBandDescriptor band;
    band.linesPerBurst=L; band.burstCount=9;
    for (bool inconsistent : {false,true}) {
        split=inconsistent;
        PipelineContext ctx;
        ctx.params=&params; ctx.strategy=&strategy;
        ctx.masterBand=ctx.slaveBand=&band;
        ctx.isTopsar=ctx.useBurstCache=true;
        ctx.masterSdr=&a; ctx.slaveSdr=&b;
        ctx.data.masterWidth=ctx.data.slaveWidth=1024;
        ctx.data.masterHeight=ctx.data.slaveHeight=9*L;
        ctx.data.linesPerBurst=L; ctx.data.burstCount=9;
        ctx.geometryAzimuth.resize(9);
        for (int i=0;i<9;++i) {
            ctx.geometryAzimuth[i].coeffs[0]=4.0;
            for (int j=1;j<=5;++j) {
                OffsetPoint p;
                p.row=i*L+128; p.col=160*j; p.aziOff=4;
                ctx.offsetPoints.append(p);
            }
        }
        assert(FineCorrelator().execute(ctx));
        for (const auto& az:ctx.geometryAzimuth)
            assert(std::abs(az.coeffs[0]-(split?4:5.3))<0.01);
    }
}
