// Standalone Qt/GDAL test target. Do not link SentinelDataReader.cpp.
// Synthetic XML cache fixture for the window path. GDAL for output and trend checks.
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


constexpr int W=512,L=256;
constexpr double hz=500,kt=-1450,cycle=0.4;
static SentinelDataReader* simulatedSlave=nullptr;
static const PipelineContext* simulated=nullptr;
SentinelDataReader::~SentinelDataReader()=default;
bool SentinelDataReader::readWindow(int x,int y,int w,int h,std::complex<float>* out) {
    assert(simulated && x>=0 && x+w<=simulated->data.slaveWidth && y/L==(y+h-1)/L);
    const bool slave=this==simulatedSlave;
    tops::BurstCarrier carrier{simulated->data.slaveWidth,L};
    simulated->attachPhase(carrier,slave ? y/L : y/L+1);
    for (int r=0;r<h;++r) for (int c=0;c<w;++c) {
        const int line=y%L+r;
        double phase=-carrier.phase(x+c,line);
        if (slave) phase=carrier.phase(x+c,line)-carrier.phase(x+c,line-0.017);
        out[r*w+c]=std::polar(1.,phase);
    }
    return true;
}

void checkContinuity() {
    constexpr int wide=24000,n=5;
    RegistrationParams params;
    RegistrationStrategy strategy;
    strategy.azimuthCorrection=AzimuthCorrection::ESD;
    strategy.useFine=false;
    SarBandDescriptor master,slave;
    master.burstCount=n;slave.burstCount=n+1;
    master.linesPerBurst=slave.linesPerBurst=L;
    PipelineContext c;
    SentinelDataReader a,b;
    simulated=&c; simulatedSlave=&b;
    c.useBurstCache=c.isTopsar=true; c.masterSdr=&a;c.slaveSdr=&b;
    c.masterBand=&master;c.slaveBand=&slave;c.params=&params;c.strategy=&strategy;
    c.data.burstCount=n;c.data.linesPerBurst=L;
    c.data.masterWidth=c.data.slaveWidth=wide;
    c.data.masterHeight=L*n;c.data.slaveHeight=L*(n+1);
    c.xmlHz=c.data.masterAzimuthFrequency=hz;
    c.xmlPhase.resize(n+1);
    c.qualityReport.azimuthGeometry["mode"]="ANX_COMMON";
    for(int j=0;j<=n;++j) {
        c.xmlPhase[j].assign(wide,{6500.,0.,0.256});
        BurstData t{};
        t.azimuthTime=QDateTime::fromMSecsSinceEpoch(1637240000000LL+400*j,Qt::UTC);
        t.subMsUs=0;
        c.slaveTiming.append(t);
        if(!j) continue;
        c.masterTiming.append(t);
        master.burstAzimuthAnxTimes.append(2+j*cycle);
        c.burstPairs.append({j-1,j,0,true});
        AzimuthPolynomial az;
        az.coeffs[1]=j==3 ? -0.24 : 0.06;
        az.coeffs[0]=-az.coeffs[1]*(j-0.5)/n;
        c.geometryAzimuth.append(az);
    }
    assert(EsdCorrector().execute(c));
    assert(c.qualityReport.esdLoop["continuityTrial"].toObject()["decision"]=="APPLIED");
    assert(c.esdApplied && std::abs(c.burstResults[2].esdShift-0.017)<0.0002);
    assert(std::abs(c.burstResults[2].aziPoly.coeffs[1])<1e-9);
    c.slaveTiming[3].subMsUs=800;
    assert(EsdCorrector().execute(c));
    assert(c.qualityReport.esdLoop["continuityTrial"].toObject()["decision"]=="NOT_ELIGIBLE");
    assert(c.burstResults[2].aziPoly.coeffs[1]==-0.24);
    simulated=nullptr;simulatedSlave=nullptr;
}

void checkTrends() {
    constexpr int width=288,lines=256,bursts=7;
    RegistrationParams params;
    SarBandDescriptor master,slave;
    PipelineContext ctx;
    ctx.isTopsar=true; ctx.params=&params;
    ctx.masterBand=&master; ctx.slaveBand=&slave;
    ctx.data.burstCount=bursts;
    ctx.data.linesPerBurst=lines;
    ctx.data.masterWidth=ctx.data.slaveWidth=width;
    ctx.data.masterHeight=ctx.data.slaveHeight=lines*bursts;
    ctx.masterLocalPath="/vsimem/trend_m.tif"; ctx.outputPath="/vsimem/trend_s.tif";
    std::mt19937 rng(67);
    std::vector<std::complex<float>> m(width*lines*bursts),s(m.size());
    for (auto& z:m) z=float(1+(rng()%1000)*0.01);
    for (int y=0;y<lines*bursts;++y) for (int x=0;x<width;++x) {
        const int i=y*width+x,b=y/lines;
        const double shift=0.03+0.009*b+0.09*x/width+(b==3 ? 0.06 : 0.);
        s[i]=m[i]*float(1-shift)+m[i-(x>0)]*float(shift);
    }
    for (bool sec:{false,true}) {
        auto path=(sec ? ctx.outputPath : ctx.masterLocalPath).toUtf8();
        auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(
            path.constData(),width,lines*bursts,1,GDT_CFloat32,nullptr);
        assert(ds && ds->GetRasterBand(1)->RasterIO(GF_Write,0,0,width,lines*bursts,
            sec?s.data():m.data(),width,lines*bursts,GDT_CFloat32,0,0)==CE_None);
        GDALClose(ds);
    }
    assert(QualityEvaluator().execute(ctx));
    const auto& report=ctx.qualityReport;
    assert(report.trendWarning && report.verifiedBursts==bursts);
    assert(report.offsetTrends["localWarnings"].toArray().size()==bursts);
    const auto range=report.offsetTrends["range"].toObject();
    assert(std::abs(range["pxPerBurst"].toDouble()-0.009)<0.002);
    auto departures=range["departures"].toArray();
    assert(departures.size()==1 && departures[0].toObject()["burst"].toInt()==4);
    assert(report.burstChecks.at(0).toObject()["trends"].toObject()["rangeAcross"].toObject()["warning"].toBool());
    assert(report.phaseStatus=="PHASE_UNVERIFIED");
    VSIUnlink("/vsimem/trend_m.tif"); VSIUnlink("/vsimem/trend_s.tif");
}

void makeSlc(const char* path,int bursts,double shift,int width=W,bool texture=false,double trialShift=99,bool blankTrial=false) {
    auto ds=GetGDALDriverManager()->GetDriverByName("GTiff")->Create(path,width,L*bursts,1,GDT_CFloat32,nullptr);
    assert(ds);
    std::vector<std::complex<float>> samples(width*L*bursts);
    std::mt19937 rng(123);
    for (int r=0;r<L*bursts;++r) {
        for (int c=0;c<width;++c) {
            const bool trial=width==W && c%64>=48;
            const double offset=trial && trialShift!=99 ? trialShift : shift;
            const double t=(r%L-L/2-offset)/hz;
            samples[r*width+c]=std::polar(texture ? 1.0+(rng()%256)/64.0 : 1.0,-3.141592653589793*kt*t*t);
            if (blankTrial && trial) samples[r*width+c]={};
        }
    }
    auto err=ds->GetRasterBand(1)->RasterIO(GF_Write,0,0,width,L*bursts,samples.data(),
                                           width,L*bursts,GDT_CFloat32,0,0);
    assert(err==CE_None);
    GDALClose(ds);
}

void checkRangeCorrection() {
    constexpr int width=2048,N=7;
    RegistrationParams params;
    params.fineWindowSize=64;
    RegistrationStrategy strategy;
    strategy.useFine=true;
    SarBandDescriptor m,s;
    m.linesPerBurst=s.linesPerBurst=L;
    m.azimuthFmRate=s.azimuthFmRate=kt;
    PipelineContext c;
    c.isTopsar=true;c.strategy=&strategy;c.params=&params;
    c.masterBand=&m;c.slaveBand=&s;
    c.data.masterWidth=c.data.slaveWidth=width;
    c.data.masterHeight=c.data.slaveHeight=N*L;
    c.data.linesPerBurst=L;c.data.burstCount=N;c.data.masterAzimuthFrequency=hz;
    GdalSlcReader mr,sr;
    c.masterReader=&mr;c.slaveReader=&sr;
    makeSlc("/vsimem/range.tif",N,0,width,true);
    assert(mr.open("/vsimem/range.tif") && sr.open("/vsimem/range.tif"));
    c.rangePoly.coeffs[0]=-0.035;
    c.rangePoly.coeffs[2]=0.07;
    assert(EsdCorrector().execute(c));
    assert(c.qualityReport.esdLoop["rangeDecision"]=="APPLIED");
    assert(std::abs(c.burstResults[0].rangePoly.coeffs[2])<0.07);
    // Withhold support from the separate validation columns.
    c.masterTiming.resize(N);
    for(auto& timing:c.masterTiming) {
        timing.firstValidSample.fill(0,L); timing.lastValidSample.fill(width-1,L);
        timing.firstValidSample[L/2]=-1;
    }
    assert(EsdCorrector().execute(c));
    assert(c.qualityReport.esdLoop["rangeDecision"]=="RETAINED");
    assert(c.burstResults[0].rangePoly.coeffs[2]==0.07);
    c.masterTiming.clear();
    c.rangePoly=RangePolynomial{};
    assert(EsdCorrector().execute(c));
    assert(c.burstResults[0].rangePoly.coeffs[2]==0);
    c.masterTiming.resize(N);
    c.masterTiming[1].firstValidSample.fill(-1,L);
    assert(!EsdCorrector().execute(c) && c.errorMessage.contains("XML mask"));
    mr.close();sr.close();VSIUnlink("/vsimem/range.tif");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    GDALAllRegister();
    BurstData maskData;
    maskData.firstValidSample.fill(5,24);maskData.lastValidSample.fill(90,24);
    maskData.firstValidSample[7]=-1; maskData.firstValidSample[13]=20;
    auto mask=tops::validRows(maskData,24,100,2);
    assert(!tops::valid(&mask,9,50) && !tops::valid(&mask,11,21));
    assert(tops::valid(&mask,11,22) && !tops::valid(&mask,11,89));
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
        assert(ctx.esdApplied==(shift!=0));
        const auto loop=ctx.qualityReport.esdLoop;
        if (shift==0) assert(loop["decision"]=="NO_CHANGE");
        else {
            assert(loop["decision"]=="ACCEPTED_FULL");
            const auto scores=loop["trials"].toArray();
            assert(scores[0].toObject()["seamRmsRad"].toDouble()>0.1);
            assert(scores[1].toObject()["seamRmsRad"].toDouble()<0.001);
            assert(ctx.esdResidualPhases.size()==16);
        }
        for (const auto& br : ctx.burstResults) assert(std::abs(br.esdShift-shift)<0.0001);
        slave.close();
        VSIUnlink("/vsimem/s.tif");
    }
    // The estimate sees +0.04 px. Only validation pixels differ.
    for (int mode=0;mode<3;++mode) {
        makeSlc("/vsimem/s.tif",4,0.04,W,false,mode==1 ? 0.02 : -0.02,mode==2);
        assert(slave.open("/vsimem/s.tif") && EsdCorrector().execute(ctx));
        const auto loop=ctx.qualityReport.esdLoop;
        assert(std::abs(loop["candidatePx"].toDouble()-0.04)<0.0001);
        assert(ctx.esdApplied==(mode==1));
        if (mode==0) assert(loop["decision"]=="REJECTED_NO_GAIN");
        if (mode==1) assert(loop["decision"]=="ACCEPTED_HALF");
        if (mode==2) assert(loop["decision"]=="INSUFFICIENT_VALIDATION");
        for (auto br:ctx.burstResults)
            assert(std::abs(br.aziPoly.coeffs[0]-(mode==1 ? 0.02 : 0.))<0.0001);
        if (mode!=1) assert(ctx.esdResidualPhases.isEmpty());
        slave.close();
        VSIUnlink("/vsimem/s.tif");
    }
    // Model the production cache: master is raw, slave already deramped.
    // The slave starts a burst earlier. Vary Kt and DC across range and burst.
    {
        SentinelDataReader a,b;
        simulated=&ctx; simulatedSlave=&b;
        ctx.useBurstCache=true; ctx.masterSdr=&a; ctx.slaveSdr=&b;
        ctx.xmlHz=hz;
        ctx.xmlPhase.resize(4);
        for (int j=0;j<4;++j) for (int x=0;x<W;++x)
            ctx.xmlPhase[j].push_back({1400+10*j+0.08*x,3*j+0.01*x,0.256});
        ctx.localPhase=ctx.xmlPhase;
        ctx.indexPhase=ctx.xmlPhase;
        ctx.scenePhase=ctx.xmlPhase;
        for(auto& burst:ctx.indexPhase) for(auto& c:burst) c.dc+=5;
        assert(EsdCorrector().execute(ctx) && ctx.esdApplied);
        const auto probes=ctx.qualityReport.esdLoop["beforeEsdComparison"].toArray();
        assert(!probes.isEmpty());
        for (auto item:probes) {
            auto phases=item.toObject()["phaseRad"].toArray();
            assert(phases.size()==4 && std::abs(phases[0].toDouble()-phases[1].toDouble())<1e-7);
        }
        ctx.localPhase.clear();ctx.indexPhase.clear();ctx.scenePhase.clear();
        assert(std::abs(ctx.burstResults[0].esdShift-0.017)<0.0001);
        ctx.xmlPhase.clear(); ctx.xmlHz=0; ctx.useBurstCache=false;
        ctx.masterSdr=nullptr; ctx.slaveSdr=nullptr;
        simulated=nullptr; simulatedSlave=nullptr;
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
    assert(ctx.qualityReport.phaseStatus=="SAMPLED_SEAMS_OK");
    assert(ctx.qualityReport.resamplingDone);
    const auto trace=ctx.qualityReport.esdLoop["phaseTrace"].toObject();
    assert(trace["ioSamples"].toInt()==9*3*128 && trace["ioChanges"].toInt()==0);
    assert(trace["seams"].toArray().size()==8);
    const auto coverage=ctx.qualityReport.esdLoop["outputCoverage"].toArray();
    assert(coverage.size()==9);
    for(auto item:coverage) {
        const auto c=item.toObject();
        assert(c["targetValidPixels"].toInt()==W*L);
        assert(c["mappedSourceValidPixels"].toInt()==c["outputValidPixels"].toInt()+c["kernelRejectedPixels"].toInt());
        assert(c["nonzeroPixels"].toInt()>0 && c["nonzeroPixels"].toInt()<=c["outputValidPixels"].toInt());
    }
    auto phases=trace["seams"].toArray().at(2).toObject()["windows"].toArray().at(0).toObject()["phaseRad"].toArray();
    assert(phases.size()==3 && std::abs(phases.at(0).toDouble())>0.1 &&
           std::abs(phases.at(1).toDouble()-phases.at(2).toDouble())<0.0001);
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
    assert(QualityEvaluator().execute(ctx));
    assert(ctx.qualityReport.seamChecks.size()==8);
    assert(ctx.qualityReport.phaseStatus=="CHECK_SEAM_PHASE");
    assert(std::abs(ctx.qualityReport.postPhaseP95-1)<0.001);
    assert(ctx.qualityReport.seamChecks[3].toObject().value("suspectBurst").toInt()==4);
    const auto damagedTrace=ctx.qualityReport.esdLoop["phaseTrace"].toObject();
    assert(damagedTrace["ioChanges"].toInt()==3*128);
    const auto jump=damagedTrace["seams"].toArray().at(3).toObject();
    assert(jump["firstContrastStage"]=="disk" && jump["aroundBurst"].toInt()==4);
    assert(ctx.qualityReport.validationStatus=="CHECK_OUTPUT_IO");
    phases=damagedTrace["seams"].toArray().at(2).toObject()["windows"].toArray().at(0).toObject()["phaseRad"].toArray();
    assert(std::abs(phases.at(2).toDouble()-phases.at(1).toDouble())>0.99);
    // Textureless patches must not assert intensity convergence.
    strategy.useFine=true;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.qualityReport.amplitudeConverged && !ctx.esdApplied);
    // A skipped correction must not suppress persisted-output QA.
    assert(ctx.qualityReport.esdLoop["decision"]=="AMPLITUDE_NOT_CONVERGED");
    assert(QualityEvaluator().execute(ctx));
    assert(ctx.qualityReport.phaseStatus=="CHECK_SEAM_PHASE" && !ctx.qualityReport.esdDone);
    assert(ctx.qualityReport.phaseSeams==8 && ctx.qualityReport.esdPhaseDeltas.isEmpty());
    assert(ctx.qualityReport.seamChecks[3].toObject()["suspectBurst"].toInt()==4);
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
    assert(ctx.qualityReport.esdLoop["decision"]=="INSUFFICIENT_SUPPORT");
    assert(SincResampler().execute(ctx));
    assert(QualityEvaluator().execute(ctx));
    assert(ctx.qualityReport.phaseSeams==1 && ctx.qualityReport.phaseStatus=="PHASE_UNVERIFIED");
    assert(ctx.qualityReport.seamChecks.size()==8 && !ctx.qualityReport.esdDone);
    slave.close();
    VSIUnlink("/vsimem/reg.tif");
    VSIUnlink("/vsimem/s.tif");
    master.close();
    VSIUnlink("/vsimem/m.tif");
    ctx.data.burstCount=1;
    assert(EsdCorrector().execute(ctx));
    assert(!ctx.esdApplied && ctx.burstResults.size()==1);
    checkContinuity();
    checkTrends();
    checkRangeCorrection();
}
