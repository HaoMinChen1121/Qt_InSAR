// Standalone Qt/GDAL test target. Do not link SentinelDataReader.cpp.
// The unsupported cache entry point must never run in this GDAL fixture.
#include "services/registration/PipelineContext.h"
#include "services/registration/steps/BurstMatcher.h"
#include "services/registration/steps/EsdCorrector.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include "services/registration/steps/SincResampler.h"
#include "services/registration/steps/QualityEvaluator.h"
#include <QCoreApplication>
#include <random>
#include "algorithms/ComplexSoA.h"
#include "algorithms/SimdMath.h"
#include <gdal_priv.h>
sar::ComplexSoAView SentinelDataReader::burstSoaView(int) { std::abort(); }
#include <cassert>
#include <cmath>
#include <cstdlib>

bool SentinelDataReader::readWindow(int,int,int,int,std::complex<float>*) { std::abort(); }

constexpr int W=512,L=256;
constexpr double hz=500,kt=-1450,cycle=0.4;
void makeSlc(const char* path,int bursts,double shift,int width=W,bool texture=false) {
    auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path,width,L*bursts,1,GDT_CFloat32,nullptr);
    assert(ds);
    std::vector<std::complex<float>> samples(width*L*bursts);
    std::mt19937 rng(123);
    for (int r=0;r<L*bursts;++r) {
        double t=(r%L-L/2-shift)/hz;
        for (int c=0;c<width;++c)
            samples[r*width+c]=std::polar(texture ? 1.0+(rng()%256)/64.0 : 1.0,-3.141592653589793*kt*t*t);
    }
    auto err=ds->GetRasterBand(1)->RasterIO(GF_Write,0,0,width,L*bursts,samples.data(),
                                           width,L*bursts,GDT_CFloat32,0,0);
    assert(err==CE_None);
    GDALClose(ds);
}

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    GDALAllRegister();
#ifdef __AVX2__
    if (!qEnvironmentVariableIsSet("TEST_SCALAR")) sar::gSimdLevel=sar::SimdLevel::AVX2;
#endif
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
    // Reproduce the old TIFF header bias, a narrower slave and all nine bursts.
    master.close();
    VSIUnlink("/vsimem/m.tif");
    m.burstCount=s.burstCount=ctx.data.burstCount=9;
    m.burstAzimuthAnxTimes.clear();
    for (int b=0;b<9;++b) {
        m.burstAzimuthAnxTimes.append(1+b*cycle);
        s.burstStartLines.append(b*L+2);
    }
    s.burstAzimuthAnxTimes=m.burstAzimuthAnxTimes;
    ctx.data.masterHeight=ctx.data.slaveHeight=L*9;
    ctx.data.slaveWidth=W-1;
    ctx.data.slaveAzimuthFmRate=kt;
    assert(BurstMatcher().execute(ctx));
    assert(ctx.slaveRowFor(9*L-1)==9*L-1);
    makeSlc("/vsimem/m.tif",9,0);
    makeSlc("/vsimem/s.tif",9,0.02,W-1);
    assert(master.open("/vsimem/m.tif") && slave.open("/vsimem/s.tif"));
    assert(EsdCorrector().execute(ctx) && ctx.esdApplied);
    assert(std::abs(ctx.burstResults.last().esdShift-0.02)<0.0001);
    ctx.outputPath="/vsimem/reg.tif";
    assert(SincResampler().execute(ctx));
    GdalSlcReader output;
    assert(output.open(ctx.outputPath));
    assert(output.width()==W && output.height()==9*L);
    auto row=output.readBandWindow(0,0,8*L+L/2,W,1);
    assert(row.size()==W && std::abs(row[W/2])>0.9 && std::abs(row.last())==0);
    // Verify persisted phase away from the chirp centre without diagnostic compensation.
    for (int b : {0,4,8}) for (int y : {L/4,3*L/4}) {
        auto z=output.readBandWindow(0,W/2,b*L+y,1,1);
        auto ref=master.readBandWindow(0,W/2,b*L+y,1,1);
        assert(z.size()==1 && ref.size()==1 && std::abs(z[0]-ref[0])<0.01f);
    }
    output.close();
    ctx.masterLocalPath="/vsimem/m.tif";
    assert(QualityEvaluator().execute(ctx));
    assert(ctx.qualityReport.coherenceBlocks>0);
    assert(ctx.qualityReport.localCoherenceMedian>0.99);
    assert(ctx.qualityReport.phaseSeams==8 && ctx.qualityReport.postPhaseP95<0.01);
    assert(ctx.qualityReport.burstChecks.size()==9);
    // Inject a one-radian step only in the fourth persisted burst.
    auto damaged=static_cast<GDALDataset*>(GDALOpen("/vsimem/reg.tif",GA_Update));
    assert(damaged);
    std::vector<std::complex<float>> last(W*L);
    auto io=[&](GDALRWFlag mode) {
        return damaged->GetRasterBand(1)->RasterIO(mode,0,3*L,W,L,last.data(),W,L,GDT_CFloat32,0,0);
    };
    assert(io(GF_Read)==CE_None);
    for(auto& z:last) z*=std::polar(1.f,1.f);
    assert(io(GF_Write)==CE_None);
    GDALClose(damaged);
    ctx.qualityReport=QualityReport{};
    assert(QualityEvaluator().execute(ctx));
    assert(std::abs(ctx.qualityReport.postPhaseP95-1)<0.001);
    assert(ctx.qualityReport.seamChecks[3].toObject().value("suspectBurst").toInt()==4);
    // Textureless patches must not assert intensity convergence.
    strategy.useFine=true;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.qualityReport.amplitudeConverged && !ctx.esdApplied);
    master.close();
    slave.close();
    makeSlc("/vsimem/m.tif",9,0,W,true);
    makeSlc("/vsimem/s.tif",9,0,W,true);
    assert(master.open("/vsimem/m.tif") && slave.open("/vsimem/s.tif"));
    ctx.data.slaveWidth=W;
    ctx.rangePoly.coeffs[0]=0.10;
    ctx.aziPoly.coeffs[0]=-0.08;
    assert(EsdCorrector().execute(ctx));
    assert(ctx.qualityReport.amplitudeConverged && ctx.qualityReport.refinementPass>1);
    assert(std::abs(ctx.burstResults[0].rangePoly.coeffs[0])<0.04);
    assert(std::abs(ctx.burstResults[0].aziPoly.coeffs[0])<0.04);
    assert(ctx.esdApplied && ctx.qualityReport.esdSeams==8);
    strategy.useFine=false;
    // One good overlap out of eight must not drive a whole-swath correction.
    slave.close();
    auto ds=static_cast<GDALDataset*>(GDALOpen("/vsimem/s.tif",GA_Update));
    assert(ds);
    std::vector<std::complex<float>> blank(W*7*L);
    auto result=ds->GetRasterBand(1)->RasterIO(GF_Write,0,2*L,W,7*L,blank.data(),
                                               W,7*L,GDT_CFloat32,0,0);
    GDALClose(ds);
    assert(result==CE_None && slave.open("/vsimem/s.tif"));
    ctx.rangePoly.coeffs[0]=0;
    ctx.aziPoly.coeffs[0]=0;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.esdApplied && ctx.qualityReport.esdSeams==1);
    slave.close();
    VSIUnlink("/vsimem/reg.tif");
    VSIUnlink("/vsimem/s.tif");
    master.close();
    VSIUnlink("/vsimem/m.tif");
    ctx.data.burstCount=1;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.esdApplied && ctx.burstResults.size()==1);
}
