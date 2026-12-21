// Standalone Qt/GDAL test target. Do not link SentinelDataReader.cpp.
// The unsupported cache entry point must never run in this GDAL fixture.
#include "services/registration/PipelineContext.h"
#include "services/registration/steps/BurstMatcher.h"
#include "services/registration/steps/EsdCorrector.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <gdal_priv.h>
#include <cassert>
#include <cmath>
#include <cstdlib>

bool SentinelDataReader::readWindow(int,int,int,int,std::complex<float>*) { std::abort(); }

constexpr int W=512,L=256;
constexpr double hz=500,kt=-1450,cycle=0.4;
void makeSlc(const char* path,int bursts,double shift) {
    auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path,W,L*bursts,1,GDT_CFloat32,nullptr);
    assert(ds);
    std::vector<std::complex<float>> samples(W*L*bursts);
    for (int r=0;r<L*bursts;++r) {
        double t=(r%L-L/2-shift)/hz;
        for (int c=0;c<W;++c)
            samples[r*W+c]=std::polar(1.0,-3.141592653589793*kt*t*t);
    }
    auto err=ds->GetRasterBand(1)->RasterIO(GF_Write,0,0,W,L*bursts,samples.data(),
                                           W,L*bursts,GDT_CFloat32,0,0);
    assert(err==CE_None);
    GDALClose(ds);
}

int main() {
    GDALAllRegister();
    RegistrationParams params;
    RegistrationStrategy strategy;
    SarBandDescriptor m,s;
    m.burstCount=3; s.burstCount=4;
    m.linesPerBurst=s.linesPerBurst=L;
    m.azimuthFmRate=s.azimuthFmRate=kt;
    m.burstAzimuthAnxTimes={1.4,1.8,2.2};
    s.burstAzimuthAnxTimes={1.,1.4,1.8,2.2};
    PipelineContext ctx;
    ctx.isTopsar=true;
    ctx.params=&params; ctx.strategy=&strategy;
    ctx.masterBand=&m; ctx.slaveBand=&s;
    ctx.data.linesPerBurst=L; ctx.data.burstCount=3;
    ctx.data.masterAzimuthFrequency=hz;
    ctx.data.masterWidth=ctx.data.slaveWidth=W;
    ctx.data.masterHeight=L*3; ctx.data.slaveHeight=L*4;
    assert(BurstMatcher().execute(ctx));
    assert(ctx.slaveRowFor(L+3)==2*L+3);
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.esdApplied && ctx.burstResults.size()==3);
    strategy.azimuthCorrection=AzimuthCorrection::ESD;
    GdalSlcReader master,slave;
    ctx.masterReader=&master; ctx.slaveReader=&slave;
    makeSlc("/vsimem/m.tif",3,0);
    assert(master.open("/vsimem/m.tif"));
    for (double shift : {0.,0.02,-0.03}) {
        makeSlc("/vsimem/s.tif",4,shift);
        assert(slave.open("/vsimem/s.tif"));
        assert(EsdCorrector().execute(ctx));
        assert(ctx.esdApplied);
        for (const auto& br : ctx.burstResults) assert(std::abs(br.esdShift-shift)<0.0001);
        slave.close();
        VSIUnlink("/vsimem/s.tif");
    }
    master.close();
    VSIUnlink("/vsimem/m.tif");
    ctx.data.burstCount=1;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.esdApplied && ctx.burstResults.size()==1);
}
