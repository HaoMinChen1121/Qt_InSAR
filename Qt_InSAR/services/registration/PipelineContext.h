#ifndef PIPELINECONTEXT_H
#define PIPELINECONTEXT_H

#include "steps/TopsXml.h"
#include "steps/TopsValidity.h"
#include "domain/params/RegistrationParams.h"
#include "dataaccess/ISarProduct.h"
#include "types/RegistrationTypes.h"
#include "domain/registration/RegistrationStrategy.h"

class GdalSlcReader;
class SentinelDataReader;

struct PipelineContext {
    const RegistrationParams* params = nullptr;
    const RegistrationStrategy* strategy = nullptr;  // ProductMode×Level 解析结果
    const SarBandDescriptor*  masterBand = nullptr;
    const SarBandDescriptor*  slaveBand  = nullptr;
    SarSensorInfo             masterSensorInfo;  // 从主产品XML解析的传感器元数据
    int pairIndex  = 0;
    int totalPairs = 0;

    // ── Step 1: 数据 ──
    SlcDataBundle  data;
    QString masterLocalPath;
    QString slaveLocalPath;
    GdalSlcReader* masterReader = nullptr;
    GdalSlcReader* slaveReader  = nullptr;
    SentinelDataReader* masterSdr = nullptr;  // TOPSAR 缓存路径
    SentinelDataReader* slaveSdr  = nullptr;
    bool useBurstCache = false;

    // ── Step 2: Burst ──
    QVector<BurstMatchPair> burstPairs;
    bool isTopsar = false;

    // 主影像行 → 辅影像行: 按 burstPairs 匹配结果 + 辅 burst 起始行映射
    // (辅影像 burst 数与主影像不同/时序错位时, 行号不能直接通用)
    int slaveRowFor(int masterRow) const {
        if (!slaveBand) return masterRow;
        int mL = data.linesPerBurst > 0 ? data.linesPerBurst : 1;
        int b = qMax(0, masterRow / mL);
        int local = masterRow - b * mL;
        int sIdx = b;
        if (burstPairs.size() > b && burstPairs[b].isValid
            && burstPairs[b].slaveBurstIdx >= 0) {
            int sc = slaveBand->burstCount;
            if (sc <= 0 || burstPairs[b].slaveBurstIdx < sc)
                sIdx = burstPairs[b].slaveBurstIdx;
        }
        int sL = slaveBand->linesPerBurst > 0 ? slaveBand->linesPerBurst : mL;
        // Sentinel-1 TOPS TIFFs contain packed bursts. Old metadata may
        // include the TIFF header in the first line of every burst.
        const int sRow0 = isTopsar ? sIdx * sL : (slaveBand->burstStartLines.size() > sIdx)
            ? slaveBand->burstStartLines[sIdx] : sIdx * sL;
        if (local >= sL) local = sL - 1;
        return sRow0 + local;
    }

    // ── Step 3: 初始偏移 ──
    QVector<BurstOffset> initialOffsets;

    // ── Step 4-5: 观测点 ──
    QVector<OffsetPoint> offsetPoints;

    // ── Step 6: 多项式 ──
    RangePolynomial   rangePoly;
    AzimuthPolynomial aziPoly;

    // ── Step 7: (复用offsetPoints, 精化后更新) ──

    // ── Step 8: ESD ──
    QVector<AzimuthPolynomial> geometryAzimuth;
    bool demGeographic = false;
    double demInverse[6] = {};
    double demNoData = -9999;
    double derampRate = 0;
    tops::PhaseTable xmlPhase;
    tops::PhaseTable localPhase,indexPhase,scenePhase;
    double xmlHz=0;
    QVector<BurstData> masterTiming, slaveTiming;
    QVector<BurstRegResult> projected,amplitude,beforeRange,beforeEsd;
    QVector<OffsetPoint> projectedPoints;
    QVector<AzimuthPolynomial> projectedAzimuth;
    std::vector<tops::Mask> targetMasks,sourceMasks;
    struct RowProbe { int x,y; QVector<std::complex<float>> values; };
    QVector<RowProbe> rowProbes;
    QJsonArray roundTrip;
    double traceKt=0;
    bool traceReady=false;
    void prepareMasks() {
        const int n=data.burstCount,L=data.linesPerBurst;
        targetMasks.assign(n,{}); sourceMasks.assign(n,{});
        for (int b=0;b<n;++b) {
            if (b<masterTiming.size())
                targetMasks[b]=tops::validRows(masterTiming[b],L,data.masterWidth,0);
            const int j=slaveRowFor(b*L)/L;
            if (j<slaveTiming.size())
                sourceMasks[b]=tops::validRows(slaveTiming[j],L,data.slaveWidth,qMax(1,params->sincWindowSize));
        }
    }
    const tops::Mask* mask(int b,bool source) const {
        const auto& masks=source ? sourceMasks : targetMasks;
        return b>=0 && b<int(masks.size()) ? &masks[b] : nullptr;
    }
    // Use the common XML range of the two master bursts. Pixel validity
    // at mapped secondary coordinates is still checked after projection.
    tops::Bounds seamRange(int b) const {
        tops::Bounds bounds{0,qMin(data.masterWidth,data.slaveWidth)-1};
        for(int i=b-1;i<=b;++i) {
            const auto* m=mask(i,false);
            if (!m) continue;
            for(auto row:*m) if (row.hi>=row.lo) {
                bounds.lo=qMax(bounds.lo,row.lo);bounds.hi=qMin(bounds.hi,row.hi);
            }
        }
        return bounds;
    }
    int seamBins(int b) const {
        const auto r=seamRange(b);
        return qMax(0,qMin(24,(r.hi-r.lo+1)/64));
    }
    tops::SeamWindow seamSample(int b,int bins,int bin,tops::SeamZone zone) const {
        const auto r=seamRange(b);
        auto win=tops::seamWindow(r.hi-r.lo+1,bins,bin,zone);
        win.x+=r.lo;
        return win;
    }
    double masterCycle(int b,double fallback) const {
        if(b<1 || b>=masterTiming.size()) return fallback;
        const auto &u=masterTiming[b-1], &v=masterTiming[b];
        if(u.subMsUs<0 || v.subMsUs<0) return fallback;
        const double dt=u.azimuthTime.msecsTo(v.azimuthTime)*0.001+(v.subMsUs-u.subMsUs)*1e-6;
        return dt>0 ? dt : fallback;
    }
    // Compare the two mapped slave UTCs at identical master UTC and slant range.
    // Local line origins may differ by entire pixels. Never compare intercepts alone.
    QJsonObject closure(int b,double hz,const QVector<BurstRegResult>& models) const {
        QJsonObject out{{"seam",b},{"status","UNAVAILABLE"}};
        const int L=data.linesPerBurst,H=data.masterHeight;
        if(!slaveBand || b<1 || b>=masterTiming.size() || b>=models.size() ||
           L<=0 || H<=0 || !(hz>0) || slaveBand->linesPerBurst!=L) return out;
        const int i=slaveRowFor((b-1)*L)/L,j=slaveRowFor(b*L)/L;
        const double shz=xmlHz>0 ? xmlHz : slaveBand->azimuthFrequency;
        if(i<0 || j!=i+1 || j>=slaveTiming.size() || !(shz>0)) return out;
        for(const auto* t:{&masterTiming[b-1],&masterTiming[b],&slaveTiming[i],&slaveTiming[j]})
            if(t->subMsUs<0 || !t->azimuthTime.isValid()) return out;
        const double m=masterCycle(b,0)*hz;
        const double s=(tops::annotationUs(slaveTiming[j])-tops::annotationUs(slaveTiming[i]))*1e-6*shz;
        if(!(m>0 && m<L && s>0 && s<L)) return out;
        const double y=(L-1-m)*0.5;
        auto mapped=[&](int k,double local,double x) {
            const auto& a=models[k].aziPoly.coeffs;
            return local+a[0]+a[1]*(k*L+local)/H+a[2]*x;
        };
        QJsonArray values;
        double worst=0;
        for(double x:{0.1,0.5,0.9}) {
            const double residual=mapped(b-1,y+m,x)-mapped(b,y,x)-s;
            if(!std::isfinite(residual)) return out;
            values.append(residual);
            worst=std::max(worst,std::abs(residual));
        }
        out["slaveFirst"]=i+1; out["slaveSecond"]=j+1;
        out["masterCyclePx"]=m;out["slaveCyclePx"]=s;
        out["closurePx"]=values;out["maxAbsPx"]=worst;
        out["status"]=worst>0.001 ? "CHECK_TIMING" : "OK";
        return out;
    }
    void attachPhase(tops::BurstCarrier& carrier,int slaveIndex) const {
        if (!xmlPhase.empty()) {
            carrier.columns=xmlPhase.at(slaveIndex).data();
            carrier.hz=xmlHz;
        }
    }
    QVector<double> esdResidualPhases;
    bool esdApplied = false;
    QVector<BurstRegResult> burstResults;

    // ── Step 9: 输出 ──
    QString outputPath;

    // ── 地形校正配准 (DEM 共享指针, 服务持有; 逐 pair 填几何映射) ──
    const std::vector<float>* demData = nullptr;  // 全量 DEM (线程安全只读)
    int     demW = 0, demH = 0;
    double  demNearRange = 0.0;   // slave 斜距范围 (DEM 列映射)
    double  demFarRange = 0.0;
    double  demRangeSpacing = 0.0;
    double  demBperp = 0.0;       // |B⊥|
    int     demSign = 1;

    // ── Step 10: 质量 ──
    QualityReport qualityReport;

    // ── 控制 ──
    bool    cancelled = false;
    QString errorMessage;
};

#endif // PIPELINECONTEXT_H
