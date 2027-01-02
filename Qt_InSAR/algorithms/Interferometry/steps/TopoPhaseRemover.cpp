#include "algorithms/Interferometry/steps/TopoPhaseRemover.h"
#include "algorithms/Interferometry/PipelineContext.h"
#include "algorithms/Interferometry/steps/GeomTable.h"
#include "sensors/Sentinel1/TOPS/TopsarDeburst.h"
#include "algorithms/Geometry/OrbitInterpolator.h"
#include "algorithms/Terrain/TerrainGrid.h"
#include "algorithms/Geometry/SarGeometry.h"
#include "io/GeoTIFF/GdalSlcReader.h"
#include "domain/SarComplexTypes.h"

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <QtMath>
#include <QDebug>
#include <QTextStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

// deburst 输出行 → 方位时间 (秒, 相对 mergeTimeRef) 的分段映射
struct RowTimeMap
{
    QVector<double> burstT0;      // 每 burst 首行时间 (s)
    QVector<int>    outStart;     // 每 burst 在 deburst 输出的起始行
    QVector<int>    discardTop;
    int azLooks = 1;
    double prf = 1.0;

    bool build(const QsarBand& band, int looks, const QDateTime& tRef)
    {
        const int N = band.burstCount;
        if (N < 1 || band.linesPerBurst < 1 || band.azimuthFrequency <= 0) return false;
        prf = band.azimuthFrequency;
        azLooks = std::max(1, looks);
        QVector<int> discardBottom;
        computeBurstDiscard(N, band.linesPerBurst, prf,
                            band.burstAzimuthTimes, discardTop, discardBottom);
        outStart.fill(0, N);
        int cum = 0;
        for (int b = 0; b < N; ++b) {
            outStart[b] = cum;
            const int valid = band.linesPerBurst - discardTop[b] - discardBottom[b];
            cum += std::max(0, valid) / azLooks;
        }
        burstT0.resize(N);
        for (int b = 0; b < N; ++b) {
            burstT0[b] = (b < band.burstAzimuthTimes.size() && band.burstAzimuthTimes[b].isValid())
                ? tRef.msecsTo(band.burstAzimuthTimes[b]) / 1000.0
                : (b * band.linesPerBurst) / prf;   // 无时间回退: 均匀 burst 间隔
        }
        return true;
    }

    // deburst 输出行 r 的方位时间 (s); 行中心 + 半多视窗
    double timeOfDeburstRow(int r) const
    {
        int b = 0;
        for (int i = 0; i < outStart.size() - 1; ++i)
            if (r >= outStart[i + 1]) b = i + 1;
        const int k = r - outStart[b];
        return burstT0[b] + (discardTop[b] + k * azLooks + azLooks * 0.5) / prf;
    }
};

} // namespace

// Step 3: 差分干涉 — DEM 地形相位去除
//   φ_topo = −4π/λ · B⊥ · h / (R·sinθ)
//   高程 h 由零多普勒定位 (轨道矢量 + burst 方位时间 + WGS84 椭球
//   + DEM 高程迭代) 逐点求取 — 替代旧版 LinearSlantRangeMapper 线性近似
bool TopoPhaseRemover::execute(IfgPipelineContext& ctx)
{
    const QString flatSrc = ctx.flatSourcePath.isEmpty()
        ? ctx.mergeOutputBase + "_ifg.tif" : ctx.flatSourcePath;
    const QString demPath = ctx.params->demPath;

    // 失败时把原因写入输出目录 (不依赖调试器日志; 进度栏同步显示)
    auto fail = [&](const QString& msg) -> bool {
        ctx.errorMessage = msg;
        QFile ef(ctx.diffOutputBase + "_error.txt");
        if (ef.open(QIODevice::WriteOnly)) {
            QString detail = msg + QStringLiteral("\n"
                "  demPath=%1\n"
                "  masterOrbit vectors=%2\n"
                "  mergeTimeRef valid=%3  masterPrf=%4  masterBand=%5\n")
                .arg(demPath)
                .arg(ctx.masterOrbit.size())
                .arg(ctx.mergeTimeRef.isValid() ? QStringLiteral("yes") : QStringLiteral("no"))
                .arg(ctx.masterPrf)
                .arg(ctx.masterBandInfo ? QStringLiteral("set") : QStringLiteral("null"));
            if (ctx.masterBandInfo)
                detail += QStringLiteral("  band burstCount=%1 linesPerBurst=%2 burstTimes=%3\n")
                    .arg(ctx.masterBandInfo->burstCount)
                    .arg(ctx.masterBandInfo->linesPerBurst)
                    .arg(ctx.masterBandInfo->burstAzimuthTimes.size());
            ef.write(detail.toUtf8());
            ef.close();
        }
        return false;
    };

    GeomTable geom;
    if (!geom.load(ctx.geomTablePath))
        return fail(QStringLiteral("TopoPhaseRemover: cannot load geom table %1")
                        .arg(ctx.geomTablePath));
    GdalSlcReader reader;
    if (!reader.open(flatSrc))
        return fail(QStringLiteral("TopoPhaseRemover: cannot open input %1").arg(flatSrc));
    const int w = reader.width(), h = reader.height();

    if (ctx.masterOrbit.size() < 2) {
        reader.close();
        return fail(QStringLiteral(
            "TopoPhaseRemover: master orbit state vectors unavailable "
            "(master must be an original SLC product, not .qsar)"));
    }
    if (!ctx.mergeTimeRef.isValid() || ctx.masterPrf <= 0 || !ctx.masterBandInfo) {
        reader.close();
        return fail(QStringLiteral(
            "TopoPhaseRemover: merge azimuth timing unavailable (mergeTimeRef/prf/band)"));
    }

    // 行→方位时间映射 (deburst 分段 + merge 裁剪)
    RowTimeMap rtm;
    if (!rtm.build(*ctx.masterBandInfo, ctx.params->azimuthLooks, ctx.mergeTimeRef)) {
        reader.close();
        return fail(QStringLiteral("TopoPhaseRemover: cannot build row-time map"));
    }

    TerrainGrid dem;
    if(w<2||h<2||qint64(w)*h>2147483647||!dem.open(demPath,ctx.params->terrainProfile)){
        reader.close();
        return fail(QStringLiteral("Invalid raster size or unconfirmed DEM/profile: %1").arg(demPath));
    }
    const SarSensorInfo& si = ctx.masterSensorInfo;
    const double wavelength = si.wavelength > 0 ? si.wavelength : ctx.params->wavelength;
    const double Bperp = ctx.params->baselinePerp;

    if(!(wavelength>0)||!std::isfinite(wavelength)||!std::isfinite(Bperp))
        return fail(QStringLiteral("Invalid wavelength or baseline"));
    constexpr int stepC=16,stepR=8;
    const int nC=2+(w-2)/stepC,nR=2+(h-2)/stepR;
    QVector<double> hGrid(nC*nR);
    const double orbitT0 = ctx.masterOrbit.first().relativeTime;
    const QDateTime orbitEpoch = ctx.masterOrbit.first().utcTime;

    auto orbitAt = [&](double tAbsSecFromTRef, double& x, double& y, double& z,
                       double& vx, double& vy, double& vz) {
        const double tRel=orbitT0+orbitEpoch.msecsTo(ctx.mergeTimeRef)/1000.0+tAbsSecFromTRef;
        interpolateOrbit(ctx.masterOrbit, tRel, x, y, z, vx, vy, vz);
    };

    QFile dbg(ctx.diffOutputBase+"_topodebug.txt");
    QTextStream trace;
    std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>
        geographic(nullptr,OCTDestroyCoordinateTransformation);
    if(qEnvironmentVariableIntValue("INSAR_TOPO_DEBUG")==1&&dbg.open(QIODevice::WriteOnly)){
        OGRSpatialReference earth,ll;
        if(!earth.importFromEPSG(4978)&&!ll.importFromEPSG(4979)){
            ll.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            geographic.reset(OGRCreateCoordinateTransformation(&earth,&ll));
        }
        trace.setDevice(&dbg);
        trace.setRealNumberPrecision(16);
        trace<<"# ir ic row col tSec sx sy sz latDeg lonDeg R\n";
    }
    for(int ir=0;ir<nR;++ir){
        if(ctx.cancelled)return false;
        const int row=std::min(ir*stepR,h-1);
        tops::State sat;
        orbitAt(rtm.timeOfDeburstRow(ctx.mergeRow0Offset+row),
                sat.pos.x,sat.pos.y,sat.pos.z,sat.vel.x,sat.vel.y,sat.vel.z);
        for(int ic=0;ic<nC;++ic){
            const int col=std::min(ic*stepC,w-1);
            double range=0,angle=0;
            if(!geom.colGeometry(col,&range,&angle))return fail(QStringLiteral("Missing range geometry"));
            tops::Vec point;
            if(geographic&&ir%std::max(1,nR/20)==0&&ic%std::max(1,nC/20)==0&&tops::ground(sat,range,0,point)){
                int ok=0;
                if(geographic->Transform(1,&point.x,&point.y,&point.z,&ok)&&ok)
                    trace<<ir<<" "<<ic<<" "<<row<<" "<<col<<" "<<rtm.timeOfDeburstRow(ctx.mergeRow0Offset+row)
                         <<" "<<sat.pos.x<<" "<<sat.pos.y<<" "<<sat.pos.z<<" "<<point.y<<" "<<point.x<<" "<<range<<"\n";
            }
            auto status=s1ifg::solveGround(sat,range,0,point,hGrid[ir*nC+ic],
                [&](tops::Vec xyz,double& height){return dem.sample(xyz.x,xyz.y,xyz.z,height);});
            if((status!=s1ifg::Direct&&status!=s1ifg::Bracketed)||dem.failed())
                return fail(QStringLiteral("Terrain intersection failed row=%1 col=%2 status=%3 io=%4")
                            .arg(row).arg(col).arg(int(status)).arg(dem.failed()));
        }
    }
    if(dbg.isOpen())trace<<"# mergeRow0Offset="<<ctx.mergeRow0Offset<<"\n";
    qDebug()<<"[TopoPhase] ECEF terrain"<<dem.report();
    QVector<double> hFull(w * h);
    {
        for (int r = 0; r < h; ++r) {
            const int ir=std::min(r/stepR,nR-2);
            const double fr=double(r-ir*stepR)/std::min(stepR,h-1-ir*stepR);
            for(int c=0;c<w;++c){
                const int ic=std::min(c/stepC,nC-2);
                const double fc=double(c-ic*stepC)/std::min(stepC,w-1-ic*stepC);
                const double v00 = hGrid[ir * nC + ic];
                const double v01 = hGrid[ir * nC + ic + 1];
                const double v10 = hGrid[(ir + 1) * nC + ic];
                const double v11 = hGrid[(ir + 1) * nC + ic + 1];
                hFull[r * w + c] = (v00 * (1 - fc) + v01 * fc) * (1 - fr)
                                 + (v10 * (1 - fc) + v11 * fc) * fr;
            }
        }
    }

    // 逐列系数 k(c) = −4π/λ · B⊥ / (R·sinθ)
    QVector<double> kc(w);
    for (int c = 0; c < w; ++c) {
        double R = 0, th = 0;
        if(!geom.colGeometry(c,&R,&th)||!(R>0)||!std::isfinite(R)||!(std::abs(std::sin(th))>1e-9))
            return fail(QStringLiteral("Invalid incidence/range column %1").arg(c));
        kc[c]=-4.0*M_PI/wavelength*Bperp/(R*std::sin(th));
    }

    // ── 旋转输出 ──
    const QString outBase = ctx.diffOutputBase;
    QDir().mkpath(QFileInfo(outBase).absolutePath());
    GDALDriverH drv = GDALGetDriverByName("GTiff");
    double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    const QString diffPath = outBase + "_diff.tif";
    const QString phasePath = outBase + "_diff_phase.tif";
    GDALDatasetH hOut = GDALCreate(drv, diffPath.toUtf8().constData(), w, h, 1, GDT_CFloat32, nullptr);
    GDALDatasetH hPh  = GDALCreate(drv, phasePath.toUtf8().constData(), w, h, 1, GDT_Float32, nullptr);
    if (!hOut || !hPh) {
        ctx.errorMessage = "TopoPhaseRemover: cannot create output";
        reader.close();  return false;
    }
    GDALSetGeoTransform(hOut, gt); GDALSetGeoTransform(hPh, gt);

    QVector<std::complex<float>> rowBuf(w);
    QVector<float> rowPhase(w);
    for (int row = 0; row < h; ++row) {
        if (ctx.cancelled) { GDALClose(hOut); GDALClose(hPh); reader.close();  return false; }
        auto rowData = reader.readBandWindow(0, 0, row, w, 1);
        for (int col = 0; col < w; ++col) {
            const double phiTopo = kc[col] * hFull[row * w + col];
            const float c = std::cos(static_cast<float>(phiTopo));
            const float s = std::sin(static_cast<float>(phiTopo));
            const auto v = rowData.size() > col ? rowData[col] : std::complex<float>(0, 0);
            const auto diffVal = std::complex<float>(
                v.real() * c + v.imag() * s,
                v.imag() * c - v.real() * s);
            rowBuf[col] = diffVal;
            rowPhase[col] = std::atan2(diffVal.imag(), diffVal.real());
        }
        GDALRasterIO(GDALGetRasterBand(hOut,1), GF_Write, 0, row, w, 1, reinterpret_cast<CFloat32*>(rowBuf.data()), w, 1, GDT_CFloat32, 0, 0);
        GDALRasterIO(GDALGetRasterBand(hPh,1),  GF_Write, 0, row, w, 1, rowPhase.data(), w, 1, GDT_Float32, 0, 0);
    }
    GDALClose(hOut); GDALClose(hPh);
    reader.close();
    

    ctx.outputBand.diffFile = QStringLiteral("diff/S1_%1_diff.tif")
        .arg(ctx.outputBand.polarization);
    ctx.outputBand.diffPhaseFile = QStringLiteral("diff/S1_%1_diff_phase.tif")
        .arg(ctx.outputBand.polarization);
    qDebug() << "[TopoPhase] SUCCESS (zero-Doppler geolocation)" << w << "x" << h
             << "->" << diffPath;
    return true;
}
