#include "algorithms/TerrainGrid.h"
#include "algorithms/HeightSolver.h"
#include "CoarseCorrelator.h"
#include <limits>
#include "../PipelineContext.h"
#include "algorithms/Correlation.h"
#include "dataaccess/impl/GdalSlcReader.h"
#include "dataaccess/impl/SentinelDataReader.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QThread>
#include <QtConcurrent>
#include <QFuture>
#include <QMutex>

// ── profiling 文件日志 ──
static QMutex gProfileMutex;
static bool gProfileFileOpened = false;
static void profileLog(const QString& msg) {
    qDebug() << msg;
    QMutexLocker lock(&gProfileMutex);
    QString path = QCoreApplication::applicationDirPath() + "/profile_coarse.txt";
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
        QTextStream ts(&f); ts << msg << "\n";
    }
}

struct CoarseWorkItem {
    int row, col;
    int slaveRow = 0;   // 经 burstPairs 匹配映射后的辅影像行
    double initRangeOff, initAziOff;
};

struct CoarseConfig {
    QString masterPath, slavePath;
    int sW, sH, winSize;
    bool useNcc;
    int searchHalf;
    bool azimuthFromOrbit = false;   // 策略: 方位偏移取轨道初值, 相关只测 range
    CorrelationMethod method = CorrelationMethod::FFT_AMPLITUDE;  // FFT 路径引擎
    SentinelDataReader* masterSdr = nullptr;
    SentinelDataReader* slaveSdr  = nullptr;
    bool useBurstCache = false;
};

struct CoarseProfile {
    qint64 readUs = 0;
    qint64 fftUs  = 0;
    qint64 peakUs = 0;
    int    count  = 0;
    void add(qint64 r, qint64 f, qint64 p) { readUs += r; fftUs += f; peakUs += p; ++count; }
};

static QVector<OffsetPoint> processCoarseBatch(
    QVector<CoarseWorkItem> batch, CoarseConfig cfg)
{
    thread_local GdalSlcReader tlMaster, tlSlave;
    thread_local QString tlMasterPath, tlSlavePath;
    thread_local CoarseProfile prof;

    int half = cfg.winSize / 2;
    QVector<OffsetPoint> results;
    results.reserve(batch.size());
    QElapsedTimer t;

    if (!cfg.useBurstCache) {
        // ── 原有路径: thread_local GdalSlcReader ──
        if (tlMasterPath != cfg.masterPath) {
            tlMaster.close();
            if (!tlMaster.open(cfg.masterPath)) return {};
            tlMasterPath = cfg.masterPath;
        }
        if (tlSlavePath != cfg.slavePath) {
            tlSlave.close();
            if (!tlSlave.open(cfg.slavePath)) return {};
            tlSlavePath = cfg.slavePath;
        }
        GdalSlcReader& mR = tlMaster;
        GdalSlcReader& sR = tlSlave;

        for (const auto& w : batch) {
            OffsetPoint pt;
            pt.row = w.row; pt.col = w.col;
            pt.rangeOff = w.initRangeOff;
            pt.aziOff   = w.initAziOff;

            int mX0 = w.col - half, mY0 = w.row - half;
            t.start();
            auto mWin = mR.readBandWindow(0, mX0, mY0, cfg.winSize, cfg.winSize);
            qint64 readTime = t.nsecsElapsed() / 1000;
            if (mWin.size() < cfg.winSize * cfg.winSize) continue;

            if (cfg.useNcc) {
                int slaveWinSz = cfg.winSize + 2 * cfg.searchHalf;
                int sX0 = w.col + (int)w.initRangeOff - half - cfg.searchHalf;
                int sY0 = w.slaveRow + (int)w.initAziOff - half - cfg.searchHalf;
                if (sX0 < 0 || sY0 < 0 || sX0 + slaveWinSz > cfg.sW || sY0 + slaveWinSz > cfg.sH) continue;
                t.start();
                auto sWin = sR.readBandWindow(0, sX0, sY0, slaveWinSz, slaveWinSz);
                readTime += t.nsecsElapsed() / 1000;
                if (sWin.size() < slaveWinSz * slaveWinSz) continue;
                t.start();
                int bestDx, bestDy; double subDx, subDy;
                pt.correlation = nccCorrelate(mWin, sWin, cfg.winSize, cfg.winSize,
                             slaveWinSz, slaveWinSz, bestDx, bestDy, subDx, subDy);
                qint64 fftTime = t.nsecsElapsed() / 1000;
                if (!cfg.azimuthFromOrbit)
                    pt.rangeOff += subDx;   // TOPS: 距离偏移=几何初值 (主辅振幅 12 天去相关≈0.1,
                                            // 相关面为噪声, 任何精化都是随机游走 — 第十八轮实测
                                            // 锁到 −3px/0px vs 真值 +2.6px 的教训)
                if (!cfg.azimuthFromOrbit) pt.aziOff += subDy;

                prof.add(readTime, fftTime, 0);
            } else {
                int sX0c = w.col + (int)w.initRangeOff - half;
                int sY0c = w.slaveRow + (int)w.initAziOff - half;
                if (sX0c < 0 || sY0c < 0 || sX0c + cfg.winSize > cfg.sW || sY0c + cfg.winSize > cfg.sH) continue;
                t.start();
                auto sWinC = sR.readBandWindow(0, sX0c, sY0c, cfg.winSize, cfg.winSize);
                readTime += t.nsecsElapsed() / 1000;
                if (sWinC.size() < cfg.winSize * cfg.winSize) continue;

                int outRows = 2 * cfg.winSize - 1, outCols = 2 * cfg.winSize - 1;
                QVector<float> surf(outRows * outCols);
                t.start();
                float maxV = correlateSurface(mWin.data(), sWinC.data(), surf.data(), cfg.winSize, cfg.winSize, cfg.method);
                qint64 fftTime = t.nsecsElapsed() / 1000;
                t.start();
                double subDx, subDy;
                findPeakSubpixel(surf.data(), outRows, outCols, subDx, subDy);
                qint64 peakTime = t.nsecsElapsed() / 1000;
                if (!cfg.azimuthFromOrbit)
                    pt.rangeOff += subDx;   // TOPS: 距离偏移=几何初值 (主辅振幅 12 天去相关≈0.1,
                                            // 相关面为噪声, 任何精化都是随机游走 — 第十八轮实测
                                            // 锁到 −3px/0px vs 真值 +2.6px 的教训)
                if (!cfg.azimuthFromOrbit) pt.aziOff += subDy;
                pt.correlation = maxV;
                prof.add(readTime, fftTime, peakTime);
            }
            results.append(pt);
        }
    } else {
        // ── 新路径: SentinelDataReader 缓存读取 ──
        SentinelDataReader& mSdr = *cfg.masterSdr;
        SentinelDataReader& sSdr = *cfg.slaveSdr;

        for (const auto& w : batch) {
            OffsetPoint pt;
            pt.row = w.row; pt.col = w.col;
            pt.rangeOff = w.initRangeOff;
            pt.aziOff   = w.initAziOff;

            int mX0 = w.col - half, mY0 = w.row - half;
            QVector<std::complex<float>> mWin(cfg.winSize * cfg.winSize);
            t.start();
            if (!mSdr.readWindow(mX0, mY0, cfg.winSize, cfg.winSize, mWin.data())) continue;
            qint64 readTime = t.nsecsElapsed() / 1000;

            if (cfg.useNcc) {
                int slaveWinSz = cfg.winSize + 2 * cfg.searchHalf;
                int sX0 = w.col + (int)w.initRangeOff - half - cfg.searchHalf;
                int sY0 = w.slaveRow + (int)w.initAziOff - half - cfg.searchHalf;
                if (sX0 < 0 || sY0 < 0 || sX0 + slaveWinSz > cfg.sW || sY0 + slaveWinSz > cfg.sH) continue;
                QVector<std::complex<float>> sWin(slaveWinSz * slaveWinSz);
                t.start();
                if (!sSdr.readWindow(sX0, sY0, slaveWinSz, slaveWinSz, sWin.data())) continue;
                readTime += t.nsecsElapsed() / 1000;
                t.start();
                int bestDx, bestDy; double subDx, subDy;
                pt.correlation = nccCorrelate(mWin, sWin, cfg.winSize, cfg.winSize,
                             slaveWinSz, slaveWinSz, bestDx, bestDy, subDx, subDy);
                qint64 fftTime = t.nsecsElapsed() / 1000;
                if (!cfg.azimuthFromOrbit)
                    pt.rangeOff += subDx;   // TOPS: 距离偏移=几何初值 (主辅振幅 12 天去相关≈0.1,
                                            // 相关面为噪声, 任何精化都是随机游走 — 第十八轮实测
                                            // 锁到 −3px/0px vs 真值 +2.6px 的教训)
                if (!cfg.azimuthFromOrbit) pt.aziOff += subDy;

                prof.add(readTime, fftTime, 0);
            } else {
                int sX0c = w.col + (int)w.initRangeOff - half;
                int sY0c = w.slaveRow + (int)w.initAziOff - half;
                if (sX0c < 0 || sY0c < 0 || sX0c + cfg.winSize > cfg.sW || sY0c + cfg.winSize > cfg.sH) continue;
                QVector<std::complex<float>> sWinC(cfg.winSize * cfg.winSize);
                t.start();
                if (!sSdr.readWindow(sX0c, sY0c, cfg.winSize, cfg.winSize, sWinC.data())) continue;
                readTime += t.nsecsElapsed() / 1000;

                int outRows = 2 * cfg.winSize - 1, outCols = 2 * cfg.winSize - 1;
                QVector<float> surf(outRows * outCols);
                t.start();
                float maxV = correlateSurface(mWin.data(), sWinC.data(), surf.data(), cfg.winSize, cfg.winSize, cfg.method);
                qint64 fftTime = t.nsecsElapsed() / 1000;
                t.start();
                double subDx, subDy;
                findPeakSubpixel(surf.data(), outRows, outCols, subDx, subDy);
                qint64 peakTime = t.nsecsElapsed() / 1000;
                if (!cfg.azimuthFromOrbit)
                    pt.rangeOff += subDx;   // TOPS: 距离偏移=几何初值 (主辅振幅 12 天去相关≈0.1,
                                            // 相关面为噪声, 任何精化都是随机游走 — 第十八轮实测
                                            // 锁到 −3px/0px vs 真值 +2.6px 的教训)
                if (!cfg.azimuthFromOrbit) pt.aziOff += subDy;
                pt.correlation = maxV;
                prof.add(readTime, fftTime, peakTime);
            }
            results.append(pt);
        }
    }

    if (prof.count > 0) {
        QString msg = QStringLiteral("[Step4 PROFILE] thread %1 | points: %2 | read: %3ms | fft: %4ms | peak: %5ms | avg/point: %6ms")
            .arg((quintptr)QThread::currentThreadId() % 1000).arg(prof.count)
            .arg(prof.readUs / 1000).arg(prof.fftUs / 1000).arg(prof.peakUs / 1000)
            .arg((prof.readUs + prof.fftUs + prof.peakUs) / prof.count / 1000);
        profileLog(msg); prof = CoarseProfile{};
    }
    return results;
}

#include "TopsGeometry.h"
#include "TopsMath.h"
namespace {
bool stateAt(const QList<OrbitStateVector>& vectors, const QDateTime& start,
             double seconds, tops::State& out) {
    if (!start.isValid()) return false;
    for (int i=1; i<vectors.size(); ++i) {
        const auto& a=vectors[i-1];
        const auto& b=vectors[i];
        if (!a.utcTime.isValid() || !b.utcTime.isValid()) continue;
        const double dt=a.utcTime.msecsTo(b.utcTime)*0.001+(b.subMsUs-a.subMsUs)*1e-6;
        const double t=seconds+a.utcTime.msecsTo(start)*0.001-a.subMsUs*1e-6;
        if (dt<=0 || t<0 || t>dt) continue;
        out=tops::hermite({{a.x,a.y,a.z},{a.vx,a.vy,a.vz}},
                          {{b.x,b.y,b.z},{b.vx,b.vy,b.vz}},dt,t/dt);
        return true;
    }
    return false;
}

// Project a complete control grid or keep the original geometry for that burst.
bool projectGrid(PipelineContext& ctx, int b, int first, int count, int cols, double& change) {
    const auto& m=*ctx.masterBand;
    const auto& s=*ctx.slaveBand;
    const int j=ctx.burstPairs[b].slaveBurstIdx;
    if (j<0 || j>=s.burstAzimuthTimes.size() || b>=m.burstAzimuthTimes.size()
        || !(m.rangeSpacing>0 && s.rangeSpacing>0 && m.nearRange>0 && s.nearRange>0
             && m.azimuthFrequency>0 && s.azimuthFrequency>0)) return false;
    const int L=ctx.data.linesPerBurst;
    const bool precise=b<ctx.masterTiming.size() && j<ctx.slaveTiming.size()
        && ctx.masterTiming[b].subMsUs>=0 && ctx.slaveTiming[j].subMsUs>=0;
    const double mt=precise ? ctx.masterTiming[b].subMsUs*1e-6 : 0;
    const double st=precise ? ctx.slaveTiming[j].subMsUs*1e-6 : 0;
    QVector<double> range(count), az(count);
    int demHits=0;
    for (int k=0; k<count; ++k) {
        const auto& pt=ctx.offsetPoints[first+k];
        const int line=pt.row-b*L;
        const double t=line/m.azimuthFrequency;
        const double distance=m.nearRange+pt.col*m.rangeSpacing;
        tops::State sat;
        if (!stateAt(ctx.params->masterOrbitVectors,precise?ctx.masterTiming[b].azimuthTime:m.burstAzimuthTimes[b],t+mt,sat)) return false;
        tops::Vec p;
        bool used=false;
        if(ctx.terrain){
            auto evaluate=[&](double z,double& h){
                if(!tops::ground(sat,distance,z,p))return s1ifg::NoIntersection;
                return ctx.terrain->sample(p.x,p.y,p.z,h)?s1ifg::Direct:s1ifg::OutsideDem;
            };
            double z=0;
            auto state=s1ifg::solveHeight(evaluate,0,z);
            used=state==s1ifg::Direct || state==s1ifg::Bracketed;
            if(used)++demHits;
        }
        if(!used && !tops::ground(sat,distance,0,p))return false;
        double ts=t, rs=0;
        if (!tops::project(p,[&](double time,tops::State& state) {
            return stateAt(ctx.params->slaveOrbitVectors,precise?ctx.slaveTiming[j].azimuthTime:s.burstAzimuthTimes[j],time+st,state);
        },ts,rs)) return false;
        range[k]=(rs-s.nearRange)/s.rangeSpacing-pt.col;
        az[k]=ts*s.azimuthFrequency-line;
        if (!std::isfinite(range[k]) || std::abs(range[k])>200 || !std::isfinite(az[k]) || std::abs(az[k])>L) return false;
    }
    const int W=ctx.data.masterWidth, H=ctx.data.masterHeight;
    const auto& left=ctx.offsetPoints[first];
    const auto& right=ctx.offsetPoints[first+cols-1];
    const auto& bottom=ctx.offsetPoints[first+count-cols];
    if (right.col==left.col || bottom.row==left.row) return false;
    const double dx=(az[cols-1]-az[0])*W/(right.col-left.col);
    const double dy=(az[count-cols]-az[0])*H/(bottom.row-left.row);
    AzimuthPolynomial model;
    model.coeffs[0]=ctx.initialOffsets[b].aziOff-0.5*dx-dy*(b+0.5)*L/H;
    if(precise && ctx.initialOffsets[b].hasAnx) {
        // Measure only. Commit the consensus after all bursts are projected.
        std::vector<double> intercepts;
        for(int k=0;k<count;++k) {
            const auto& p=ctx.offsetPoints[first+k];
            intercepts.push_back(az[k]-dy*p.row/H-dx*p.col/W);
        }
        change=tops::midpointMedian(intercepts)-model.coeffs[0];
        qDebug()<<"[Timing] burst"<<b+1<<"projected minus ANX (px)"<<change;
    }
    model.coeffs[1]=dy;
    model.coeffs[2]=dx;
    for (int k=0;k<count;++k) {
        auto& pt=ctx.offsetPoints[first+k];
        pt.rangeOff=range[k];
        pt.aziOff=model.coeffs[0]+dy*pt.row/H+dx*pt.col/W;
    }
    ctx.geometryAzimuth[b]=model;
    ctx.demHits+=demHits;
    qDebug() << "[TOPS] projected burst" << b << "points" << count << "DEM hits" << demHits;
    return true;
}
}

bool CoarseCorrelator::execute(PipelineContext& ctx) {
    QElapsedTimer stepTimer;
    stepTimer.start();

    const auto& p = *ctx.params;
    int sW = ctx.data.slaveWidth, sH = ctx.data.slaveHeight;
    int w = ctx.data.masterWidth, h = ctx.data.masterHeight;
    int N = ctx.data.burstCount, L = ctx.data.linesPerBurst;
    int nPerBurst = p.offsetPerBurst;
    int winSize = p.coarseWindowSize;
    bool useNcc = ctx.strategy
        && ctx.strategy->coarseCorr == CorrelationMethod::NCC;
    int searchHalf = useNcc ? p.coarseSearchWindow : 0;

    if (ctx.isTopsar) {
        // Seed a 2-D grid. Only the fine stage measures range residuals.
        ctx.offsetPoints.clear();
        if (N <= 0 || L <= 0 || w<=0 || h<=0 || ctx.burstPairs.size()<N || ctx.initialOffsets.size() < N) {
            ctx.errorMessage = "Missing TOPS burst geometry";
            return false;
        }
        const auto grid = tops::grid(nPerBurst);
        const int cols=grid.cols, rows=grid.rows;
        const int count = rows * cols;
        ctx.geometryAzimuth.fill(AzimuthPolynomial{},N);
        std::vector<double> changes(N,std::numeric_limits<double>::quiet_NaN());
        QJsonArray details;
        bool allAnx=true;
        for (int b = 0; b < N; ++b) {
            for (int k = 0; k < count; ++k) {
                OffsetPoint pt;
                pt.row = b*L + (2*(k/cols)+1)*L/(2*rows);
                pt.col = (2*(k%cols)+1)*w/(2*cols);
                pt.rangeOff = ctx.initialOffsets[b].rangeOff;
                pt.aziOff = ctx.initialOffsets[b].aziOff;
                ctx.offsetPoints.append(pt);
            }
            ctx.geometryAzimuth[b].coeffs[0]=ctx.initialOffsets[b].aziOff;
            const int before=ctx.demHits;
            if(ctx.terrain)ctx.demRequested+=count;
            const bool projected=projectGrid(ctx,b,b*count,count,cols,changes[b]);
            const auto& seed=ctx.initialOffsets[b];
            allAnx=allAnx && seed.hasAnx;
            const auto& model=ctx.geometryAzimuth[b];
            QJsonObject row{{"burst",b+1},{"projected",projected},{"hasAnx",seed.hasAnx},
                {"seedPx",seed.aziOff},{"slopeAlong",model.coeffs[1]},{"slopeAcross",model.coeffs[2]}};
            if (std::isfinite(changes[b])) row["projectedMinusAnxPx"]=changes[b];
            if(ctx.terrain){row["demHits"]=ctx.demHits-before;row["demRequested"]=count;}
            details.append(row);
            if (!projected) qWarning()<<"[TOPS] geometry fallback for burst"<<b+1;
        }
        if(ctx.terrain && ctx.terrain->failed()){
            ctx.errorMessage=QStringLiteral("地形或垂直改正格网读取失败");
            return false;
        }
        if(ctx.terrain && !ctx.demHits){
            ctx.errorMessage=QStringLiteral("DEM 控制点零命中，请检查覆盖、坐标系、NoData 和轨道投影");
            return false;
        }
        const auto common=tops::commonIntercept(changes);
        const bool apply=allAnx && common.accepted;
        const double delta=apply ? common.shift : 0;
        for (int b=0;b<N;++b) {
            ctx.geometryAzimuth[b].coeffs[0]+=delta;
            for (int k=0;k<count;++k) ctx.offsetPoints[b*count+k].aziOff+=delta;
            auto row=details.at(b).toObject();
            row["interceptPx"]=ctx.geometryAzimuth[b].coeffs[0];
            if (std::isfinite(changes[b])) row["unappliedPx"]=changes[b]-delta;
            details[b]=row;
        }
        ctx.projectedPoints=ctx.offsetPoints;
        ctx.projectedAzimuth=ctx.geometryAzimuth;
        const QString mode=apply ? "ANX_COMMON" : allAnx ? "ANX_ONLY" : "INITIAL_GRID";
        ctx.qualityReport.azimuthGeometry={{"mode",mode},{"commonPx",delta},
            {"madPx",common.mad},{"support",common.support},{"valid",common.valid},{"bursts",details}};
        qDebug()<<"[AzGeometry]"<<mode<<"common / MAD (px)"<<delta<<common.mad
                <<"support"<<common.support<<"/"<<N;
        return true;
    }

    QVector<CoarseWorkItem> items;
    items.reserve(N * nPerBurst);
    for (int b = 0; b < N; ++b) {
        int startRow = b * L;
        for (int k = 0; k < nPerBurst; ++k) {
            CoarseWorkItem wi;
            wi.row = startRow + (k + 1) * L / (nPerBurst + 1);
            double colFrac = (nPerBurst > 1)
                ? (0.1 + 0.8 * k / (nPerBurst - 1.0)) : 0.5;
            wi.col = static_cast<int>(w * colFrac);
            wi.slaveRow = ctx.slaveRowFor(wi.row);
            for (const auto& io : ctx.initialOffsets)
                if (io.burstIndex == b) { wi.initRangeOff = io.rangeOff; wi.initAziOff = io.aziOff; break; }
            items.append(wi);
        }
    }

    int nThreads = qBound(1, QThread::idealThreadCount(), 12);
    int batchSize = qMax(1, (items.size() + nThreads * 4 - 1) / (nThreads * 4));
    QList<QVector<CoarseWorkItem>> batches;
    for (int i = 0; i < items.size(); i += batchSize) {
        QVector<CoarseWorkItem> batch;
        for (int j = i; j < qMin(i + batchSize, items.size()); ++j)
            batch.append(items[j]);
        batches.append(batch);
    }

    qDebug() << QStringLiteral("[Step4] Parallel coarse: %1 points, %2 threads, %3 batches")
        .arg(items.size()).arg(nThreads).arg(batches.size());

    CoarseConfig cfg;
    cfg.masterPath = ctx.masterLocalPath.isEmpty() ? ctx.masterBand->rasterPath : ctx.masterLocalPath;
    cfg.slavePath  = ctx.slaveLocalPath.isEmpty()  ? ctx.slaveBand->rasterPath  : ctx.slaveLocalPath;
    cfg.sW = sW; cfg.sH = sH;
    cfg.winSize = winSize;
    cfg.useNcc = useNcc;
    cfg.searchHalf = searchHalf;
    cfg.method = ctx.strategy ? ctx.strategy->coarseCorr
                              : CorrelationMethod::FFT_AMPLITUDE;
    // 策略驱动: OrbitGeometry/Hybrid → 方位取轨道初值 (TOPS 硬结论)
    cfg.azimuthFromOrbit = !ctx.strategy
        || ctx.strategy->azimuthModel == AzimuthOffsetModel::OrbitGeometry
        || ctx.strategy->azimuthModel == AzimuthOffsetModel::Hybrid;
    cfg.masterSdr = ctx.masterSdr;
    cfg.slaveSdr  = ctx.slaveSdr;
    cfg.useBurstCache = ctx.useBurstCache;

    qint64 dispatchUs = stepTimer.nsecsElapsed() / 1000;

    QElapsedTimer futureTimer;
    futureTimer.start();
    QList<QFuture<QVector<OffsetPoint>>> futures;
    for (int i = 0; i < batches.size(); ++i)
        futures.append(QtConcurrent::run(processCoarseBatch, batches[i], cfg));

    ctx.offsetPoints.clear();
    ctx.offsetPoints.reserve(items.size());
    for (auto& f : futures)
        ctx.offsetPoints.append(f.result());
    qint64 computeUs = futureTimer.nsecsElapsed() / 1000;

    int validN = 0;
    double minR=1e9, maxR=-1e9, minA=1e9, maxA=-1e9, sumR=0, sumA=0;
    for (const auto& pt : ctx.offsetPoints) {
        if (pt.correlation >= p.correlationThreshold) {
            ++validN;
            if (pt.rangeOff < minR) minR = pt.rangeOff;
            if (pt.rangeOff > maxR) maxR = pt.rangeOff;
            if (pt.aziOff < minA) minA = pt.aziOff;
            if (pt.aziOff > maxA) maxA = pt.aziOff;
            sumR += pt.rangeOff; sumA += pt.aziOff;
        }
    }
    qint64 totalUs = stepTimer.nsecsElapsed() / 1000;
    QString timingMsg = QStringLiteral("[Step4 TIMING] dispatch:%1ms compute+wait:%2ms total:%3ms")
        .arg(dispatchUs / 1000).arg(computeUs / 1000).arg(totalUs / 1000);
    profileLog(timingMsg);
    qDebug() << QStringLiteral("[Step4] %1 coarse %2/%3 valid range:[%4,%5]avg=%6 azi:[%7,%8]avg=%9")
        .arg(correlationMethodName(ctx.strategy ? ctx.strategy->coarseCorr
                                                : CorrelationMethod::FFT_AMPLITUDE))
        .arg(validN).arg(ctx.offsetPoints.size())
        .arg(minR,0,'f',2).arg(maxR,0,'f',2).arg(validN>0?sumR/validN:0,0,'f',2)
        .arg(minA,0,'f',2).arg(maxA,0,'f',2).arg(validN>0?sumA/validN:0,0,'f',2);
    return validN >= 6;
}
