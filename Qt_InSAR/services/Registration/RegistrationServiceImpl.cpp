#include "products/ProductDirectory.h"
#include "products/Stage.h"
#include "core/Utilities/Version.h"
#include "algorithms/Terrain/TerrainGrid.h"
#include "services/Registration/RegistrationServiceImpl.h"
#include "services/Registration/PipelineContext.h"
#include "services/Registration/OrbitPair.h"
#include "sensors/Sentinel1/TOPS/TopsPairAudit.h"
#include "services/Registration/strategy/StrategyFactory.h"
#include "services/Registration/strategy/ProductDetector.h"
#include "services/Registration/strategy/PipelineBuilder.h"
#include "algorithms/Registration/steps/IRegStep.h"
#include "sensors/Sentinel1/SentinelDataReader.h"

#include "io/SarProductFactory.h"
#include "algorithms/Interferometry/BaselineDiagnostics.h"
#include <QTemporaryDir>
#include "io/GeoTIFF/GdalSlcReader.h"
#include "io/QSAR/QsarIO.h"
#include "io/SAFE/SlcAnnotation.h"
#include "domain/QsarProduct.h"

#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QApplication>
#include <QFile>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>
#include <limits>

RegistrationServiceImpl::RegistrationServiceImpl(QObject* parent)
    : IRegistrationService(parent) {}

void RegistrationServiceImpl::setParams(const RegistrationParams& p) { mCancelled=false; mParams = p; mParams.useAutomaticIwRegistration(); }
RegistrationParams RegistrationServiceImpl::params() const { return mParams; }
bool RegistrationServiceImpl::isRunning() const { return mRunning; }
void RegistrationServiceImpl::cancel() { mCancelled = true; }

void RegistrationServiceImpl::execute() {
    mRunning = true;
    GDALAllRegister();

    QString mProd = mParams.masterProductPath.isEmpty() ? mParams.masterPath : mParams.masterProductPath;
    QString sProd = mParams.slaveProductPath.isEmpty() ? mParams.slavePath : mParams.slaveProductPath;

    QScopedPointer<ISarProduct> master(createSarProduct(mProd));
    QScopedPointer<ISarProduct> slave(createSarProduct(sProd));
    if (!master || !master->open(mProd)) {
        emit errorOccurred(QStringLiteral("无法打开主产品: %1").arg(mProd));
        emit finished(false, {}); mRunning = false; return;
    }
    if (!slave || !slave->open(sProd)) {
        emit errorOccurred(QStringLiteral("无法打开辅产品: %1").arg(sProd));
        emit finished(false, {}); mRunning = false; return;
    }

    const auto supported = [](ISarProduct* product) {
        const auto info = product->sensorInfo();
        const auto bands = product->bands();
        return info.productType == SarProductType::SLC && !bands.isEmpty()
            && ProductDetector::detect(info, bands.first().burstCount) == ProductMode::TOPS_IW;
    };
    if (!supported(master.data()) || !supported(slave.data())) {
        emit errorOccurred(QStringLiteral("自动配准需要两幅 Sentinel-1 IW SLC 产品"));
        emit finished(false, {}); mRunning = false; return;
    }
    mParams.useAutomaticIwRegistration();
    // 从轨道向量计算基线
    SarSensorInfo mSi = master->sensorInfo();
    RegistrationParams resolved = mParams;
    orbitpair::Pair orbits;
    auto& pm=orbits.master;
    auto& ps=orbits.slave;
    try {
        auto scene=[](ISarProduct* product,const QString& path){
            return orbitpair::Input{orbitpair::sceneFor(product->allAnnotations()),path,product->orbitStateVectors()};
        };
        orbits=orbitpair::resolve(scene(master.data(),mProd),scene(slave.data(),sProd),
            auxdata::Settings::load(),mCancelled,[this](QString msg){emit progressChanged(0,msg);});
        resolved.masterOrbitVectors=pm.vectors;
        resolved.slaveOrbitVectors=ps.vectors;
        auto publish=[this](const QString& path,const orbitpair::Arc& arc){
            const auto& a=arc.audit;
            auto label=a["type"].toString()+" · "+a["origin"].toString();
            if(!arc.file.isEmpty())label+=QStringLiteral(" · 校验通过\n%1 至 %2\nEOF 共 %3 个向量，使用 %4 个\n%5")
                .arg(a["validFrom"].toString(),a["validTo"].toString()).arg(a["fileStates"].toInt())
                .arg(arc.vectors.size()).arg(arc.file);
            else label+=QStringLiteral(" · 回退");
            emit orbitSelected(path,label);
        };
        publish(mProd,pm);publish(sProd,ps);
    } catch(const std::exception& e){
        mRunning=false;emit errorOccurred(QString::fromUtf8(e.what()));emit finished(false,{});return;
    }
    baseline641::Report diagnostics;
    sar::BaselineResult baseline;
    if (mParams.estimateBaseline || mParams.baselineOnly) {
        diagnostics = baseline641::analyze(master->allAnnotations(),slave->allAnnotations(),orbits);
        diagnostics.json["masterProduct"]=QFileInfo(mProd).fileName();
        diagnostics.json["slaveProduct"]=QFileInfo(sProd).fileName();
        baseline=diagnostics.result;
        const auto scene=diagnostics.json["scene"].toObject();
        if(baseline.valid){
            mParams.baselinePerp=baseline.perpBaseline;
            mParams.baselinePar=baseline.parBaseline;
            emit progressChanged(0,QStringLiteral("主景中心 %1  中心斜距 %2 m  垂直轴 LOS × 速度")
                .arg(scene["timeUTC"].toString()).arg(scene["centerM"].toDouble(),0,'f',3));
        } else {
            emit progressChanged(0,QStringLiteral("基线参考点无效，检查有效采样范围与轨道覆盖"));
        }
        for(const auto row:diagnostics.json["swaths"].toArray()){
            const auto iw=row.toObject();
            const auto label=iw["swath"].toString();
            if(!iw["valid"].toBool()){
                emit progressChanged(0,label+QStringLiteral(" 基线无有效解"));
                continue;
            }
            emit progressChanged(0,QStringLiteral("%1  垂直 %2 m  平行 %3 m  有效 Burst %4/%5")
                .arg(label).arg(iw["perpendicularM"].toDouble(),0,'f',4)
                .arg(iw["parallelM"].toDouble(),0,'f',4).arg(iw["validBursts"].toInt())
                .arg(iw["bursts"].toArray().size()));
        }
        if(diagnostics.json["failedDiagnostics"].toInt())
            emit progressChanged(0,QStringLiteral("警告：部分 IW 或 Burst 诊断无效，请核查基线报告"));
    }
    if(mParams.baselineOnly){
        const auto root=mParams.outputDir.isEmpty()
            ? QDir(auxdata::Settings::load().cache).filePath("reports") : mParams.outputDir;
        QDir().mkpath(root);
        productdir::Run dir(root,"S1","00_BASELINE",mProd,sProd);
        if(!dir.isValid() || !diagnostics.save(dir.path())){
            emit errorOccurred(QStringLiteral("无法写入基线报告 ")+root);
            mRunning=false;emit finished(false,{});return;
        }
        dir.setAutoRemove(false);
        emit progressChanged(0,QStringLiteral("基线报告 ")+dir.filePath("baseline_quality.json"));
    }
    if(baseline.valid)
        emit progressChanged(mParams.baselineOnly?100:0,QStringLiteral("基线估算  垂直 %1 m  平行 %2 m  时间 %3 天")
            .arg(baseline.perpBaseline,0,'f',3).arg(baseline.parBaseline,0,'f',3).arg(baseline.temporalBaseline,0,'f',3));
    if(mParams.baselineOnly){
        if(!baseline.valid) emit errorOccurred(QStringLiteral("轨道基线估算失败"));
        mRunning=false;emit finished(baseline.valid,{});return;
    }
    // 分块读取高程，按输入基准转换到椭球高。
    resolved.baselinePerp=mParams.baselinePerp;
    resolved.baselinePar=mParams.baselinePar;
    TerrainGrid terrain;
    QJsonArray demAudit;
    const QString demPath=mParams.demPath.isEmpty()?qEnvironmentVariable("INSAR_TERRAIN_DEM"):mParams.demPath;
    if(!demPath.isEmpty()){
        bool opened=false;
        try { opened=terrain.open(demPath,mParams.terrainProfile); }
        catch(const std::bad_alloc&) {
            emit errorOccurred(QStringLiteral("配准 DEM 内存不足，请裁剪至影像覆盖范围"));
            mRunning=false;emit finished(false,{});return;
        }
        if(!opened){
            emit errorOccurred(QStringLiteral("配准 DEM 读取或坐标转换初始化失败，请检查 CRS、仿射参数和栅格 %1").arg(demPath));
            mRunning=false;emit finished(false,{});return;
        }
        emit progressChanged(0,QStringLiteral("配准 DEM %1，按椭球高（米）采样").arg(terrain.crs));
    }
    const auto& mBands = master->bands();
    const auto& sBands = slave->bands();

    struct BandPair { SarBandDescriptor m, s; };
    QVector<BandPair> pairs;
    for (const auto& mb : mBands)
        for (const auto& sb : sBands)
            if (mb.subSwath == sb.subSwath && mb.polarization == sb.polarization)
                { pairs.append({mb, sb}); break; }

    if (pairs.isEmpty()) {
        emit errorOccurred(QStringLiteral("未找到可配对的波段"));
        emit finished(false, {}); mRunning = false; return;
    }

    QString slaveDate;
    if (!mParams.slaveDisplayName.isEmpty()) {
        auto dp = mParams.slaveDisplayName.split('_');
        if (dp.size() >= 2) slaveDate = dp[1];
    }
    QString prefix = slaveDate.isEmpty() ? mParams.outputPrefix : slaveDate + "_" + mParams.outputPrefix;

    int succeeded = 0; QString lastOut;
    QString lastCoarseMethod = QStringLiteral("FFT");
    QVector<QualityReport> pairQuality;                 // 逐成功 pair 质量 (metadata.quality 汇总)
    QStringList regPol;
    for(const auto &item:pairs)if(!regPol.contains(item.m.polarization))regPol<<item.m.polarization;
    regPol.sort();
    productdir::Run registration(mParams.outputDir.isEmpty()?QDir::tempPath():mParams.outputDir,"S1","01_COREG",mProd,sProd,regPol.join("_"));
    if(!registration.isValid()){mRunning=false;emit errorOccurred("无法创建配准目录");emit finished(false,{});return;}
    QVector<QVector<BurstRegResult>> pairBurstResults;  // 逐成功 pair ESD 结果 (metadata.tops)
    QVector<int> okPairIdx;                             // 成功 pair 在 pairs 中的索引
    for (int i = 0; i < pairs.size(); ++i) {
        if (mCancelled) break;
        emit progressChanged(i * 100 / pairs.size(),
            QStringLiteral("配准 %1/%2: %3 %4").arg(i+1).arg(pairs.size())
                .arg(pairs[i].m.subSwath).arg(pairs[i].m.polarization));

        QString pairName = QStringLiteral("%1of%2_%3_%4")
            .arg(i+1).arg(pairs.size()).arg(pairs[i].m.subSwath).arg(pairs[i].m.polarization);
        QString outPath = registration.path() + "/" + prefix + "_" + pairName + "_reg.tif";

        const auto productMode = ProductMode::TOPS_IW;
        RegistrationStrategy strat = StrategyFactory::create(productMode, ProcessingLevel::High);
        lastCoarseMethod = strat.offsetModel==OffsetModelKind::TOPS
            ? QStringLiteral("Orbit geometry") : correlationMethodName(strat.coarseCorr);
        qDebug() << "[Reg] strategy:" << productModeName(productMode)
                 << "level=" << processingLevelName(mParams.level)
                 << "coarse=" << lastCoarseMethod
                 << "fine=" << strat.useFine
                 << "esd=" << (strat.azimuthCorrection == AzimuthCorrection::ESD);


        PipelineContext ctx;
        ctx.params     = &resolved;
        ctx.terrain=demPath.isEmpty()?nullptr:&terrain;
        ctx.strategy   = &strat;
        ctx.masterBand = &pairs[i].m;
        ctx.slaveBand  = &pairs[i].s;
        const auto& sb=*ctx.slaveBand;
        auto xml=slave->allAnnotations().value(sb.subSwath+"/"+sb.polarization);
        auto masterXml=master->allAnnotations().value(sb.subSwath+"/"+sb.polarization);
        orbitpair::applyArc(masterXml,orbits.master);
        orbitpair::applyArc(xml,orbits.slave);
        ctx.masterTiming=masterXml.burstList;
        ctx.slaveTiming=xml.burstList;
        QJsonArray masterAudit,slaveAudit;
        const auto& mb=*ctx.masterBand;
        tops::xmlTable(masterXml,mb.rasterSize.width(),mb.linesPerBurst,mb.burstCount,
                       tops::PhaseMode::Common,&masterAudit);
        auto makeTable=[&](tops::PhaseMode mode,QJsonArray* audit=nullptr) {
            return tops::xmlTable(xml,sb.rasterSize.width(),sb.linesPerBurst,sb.burstCount,mode,audit);
        };
        ctx.xmlPhase=makeTable(tops::PhaseMode::Common,&slaveAudit);
        if (!ctx.xmlPhase.empty()) {
            if (qEnvironmentVariableIntValue("INSAR_PHASE_TRIALS")==1) {
                ctx.localPhase=makeTable(tops::PhaseMode::Local);
                ctx.indexPhase=makeTable(tops::PhaseMode::Index);
                ctx.scenePhase=makeTable(tops::PhaseMode::SceneSpeed);
            }
            for (auto entry:slaveAudit) {
                const auto row=entry.toObject();
                qDebug()<<"[BurstPhase]"<<sb.subSwath<<sb.polarization<<row["burst"].toInt()
                        <<"FM/DC"<<row["fm"].toInt()<<row["dc"].toInt()
                        <<"local/common"<<row["first"].toInt()<<row["referenceColumn"].toInt()
                        <<"centre"<<row["samples"].toArray().at(1).toObject();
            }
            ctx.xmlHz=1./xml.azimuthTimeInterval;
            qDebug()<<"[TOPS] XML phase model, bursts"<<sb.burstCount<<"mid Kt"<<ctx.xmlPhase[0][sb.rasterSize.width()/2].kt;
        } else qWarning()<<"[TOPS] XML model unavailable, measured carrier fallback";
        ctx.masterSensorInfo = master->sensorInfo();
        ctx.pairIndex  = i;
        ctx.totalPairs = pairs.size();
        ctx.outputPath = outPath;

        // 运行管道 (步骤链由策略构建; 阶段4: 所有策略返回相同的 11 步)
        QVector<IRegStep*> steps = buildPipelineSteps(strat);

        bool ok = true;
        for (int si = 0; si < steps.size(); ++si) {
            if (mCancelled) { ok = false; break; }
            QString label=steps[si]->name();
            if (strat.offsetModel==OffsetModelKind::TOPS) {
                if (label.contains("Coarse Correlator")) label=QStringLiteral("4. 轨道几何控制点");
                if (label.contains("Offset Extractor")) label=QStringLiteral("5. 保留几何控制点");
                if (label.contains("Fine Correlator")) {
                    label=strat.useFine ? QStringLiteral("6. 二维幅度 ZNCC 精化") : QStringLiteral("6. 跳过精化");
                }
                if (label.contains("Polynomial Fitter")) label=QStringLiteral("7. 距离偏移拟合");
                if (label.contains("ESD Corrector") && (ctx.data.burstCount<2 ||
                    strat.azimuthCorrection!=AzimuthCorrection::ESD))
                    label=QStringLiteral("8. 初始化逐 Burst 偏移（跳过 ESD）");
            }
            emit progressChanged(100 * (i * steps.size() + si) / (pairs.size() * steps.size()),
                QStringLiteral("[%1/%2] %3").arg(i+1).arg(pairs.size()).arg(label));
            if (!steps[si]->execute(ctx)) {
                qWarning() << "[Reg] step failed:" << steps[si]->name() << ctx.errorMessage;
                ok = false; break;
            }
        }

        // 清理 reader
        if (ctx.masterReader) {
            ctx.masterReader->close();
            delete ctx.masterReader;
            ctx.masterReader = nullptr;
        }
        if (ctx.slaveReader) {
            ctx.slaveReader->close();
            delete ctx.slaveReader;
            ctx.slaveReader = nullptr;
        }
        // 清理 SentinelDataReader
        if (ctx.masterSdr) {
            ctx.masterSdr->close();
            delete ctx.masterSdr;
            ctx.masterSdr = nullptr;
        }
        if (ctx.slaveSdr) {
            ctx.slaveSdr->close();
            delete ctx.slaveSdr;
            ctx.slaveSdr = nullptr;
        }
        if(ctx.terrain){
            demAudit.append(QJsonObject{{"pair",pairName},{"requested",ctx.demRequested},{"used",ctx.demHits},
                {"success",ok},{"error",ctx.errorMessage}});
            if(!ok && !ctx.errorMessage.isEmpty())emit errorOccurred(pairName+" "+ctx.errorMessage);
            if(ok && ctx.demHits<ctx.demRequested)
                emit progressChanged(100*(i+1)/pairs.size(),QStringLiteral("%1 部分控制点沿用椭球或初始几何").arg(pairName));
            emit progressChanged(100*(i+1)/pairs.size(),
                QStringLiteral("%1 DEM 有效控制点 %2/%3").arg(pairName).arg(ctx.demHits).arg(ctx.demRequested));
        }
        qDeleteAll(steps);
        steps.clear();

        qDebug() << QStringLiteral("[Reg] pair %1/%2 done").arg(i+1).arg(pairs.size());

        if (ok) {
            ++succeeded; lastOut = outPath;
            okPairIdx.append(i);
            auto& geometry=ctx.qualityReport.azimuthGeometry;
            if(ctx.isTopsar){
                QJsonArray matches;
                for(const auto& m:ctx.burstPairs)
                    matches.append(QJsonObject{{"master",m.masterBurstIdx},{"slave",m.slaveBurstIdx},
                        {"residualSec",m.timeDeltaSec},{"valid",m.isValid}});
                geometry["burstMatchMethod"]=ctx.burstMatchMethod;
                geometry["burstMatches"]=matches;
                geometry["masterBurstCount"]=ctx.data.burstCount;
                geometry["slaveBurstCount"]=ctx.slaveBand->burstCount;
            }
            geometry["masterPhase"]=masterAudit;
            geometry["slavePhase"]=slaveAudit;
            geometry["phaseMode"]=slaveAudit.isEmpty() ? "MEASURED_FALLBACK" : "COMMON_REFERENCE";
            pairQuality.append(ctx.qualityReport);
            pairBurstResults.append(ctx.burstResults);
            qDebug() << QStringLiteral("[Reg] %1 OK rmse=%2 corr=%3")
                .arg(pairName).arg(ctx.qualityReport.offsetRmse, 0, 'f', 4)
                .arg(ctx.qualityReport.meanCorrelation, 0, 'f', 4);
        }
        QApplication::processEvents();
    }

    if(mCancelled){
        mRunning=false;emit errorOccurred(QStringLiteral("已取消，未发布配准产品"));emit finished(false,{});return;
    }
    // QSAR 输出
    if (succeeded > 0) {
        QsarProduct qsar;
        qsar.productType = "RegisteredSLC";
        qsar.created = QDateTime::currentDateTime().toString(Qt::ISODate);
        qsar.sourceMaster = mParams.masterDisplayName;
        qsar.sourceSlave  = mParams.slaveDisplayName;
        qsar.coarseMethod = lastCoarseMethod;
        qsar.resamplingMethod = mParams.resamplingMethod;
        qsar.outputPrefix = mParams.outputPrefix;

        // ═══ Product Metadata (schema v2.0, 产品自描述) ═══
        ProductMetadata& meta = qsar.metadata;

        // pair 语义: 谁和谁配准、何时采集
        meta.pair.masterId = mParams.masterDisplayName;
        meta.pair.slaveId  = mParams.slaveDisplayName;
        meta.pair.masterTime = mSi.acquisitionStart.toString(Qt::ISODate);
        meta.pair.slaveTime  = slave->sensorInfo().acquisitionStart.toString(Qt::ISODate);

        // 轨道 (master/slave 各一份, 产品级; 下游基线/地理编码不再回找 XML)
        auto fillOrbit = [](QsarOrbitMeta& om, const QList<OrbitStateVector>& svs,
                            const QString& dir) {
            om.source = QStringLiteral("annotation");
            om.direction = dir;
            if (!svs.isEmpty())
                om.referenceTime = svs.first().utcTime.toString(Qt::ISODate);
            om.stateVectors = svs.toVector();
        };
        fillOrbit(meta.orbitMaster, resolved.masterOrbitVectors, mSi.orbitDirection);
        fillOrbit(meta.orbitSlave, resolved.slaveOrbitVectors,
                  slave->sensorInfo().orbitDirection);
        meta.orbitMaster.audit=pm.audit;
        meta.orbitSlave.audit=ps.audit;
        if(!pm.file.isEmpty()){
            meta.orbitMaster.source=meta.orbitSlave.source=orbits.source;
            meta.orbitMaster.orbitFile=pm.file;meta.orbitSlave.orbitFile=ps.file;
        }

        // baseline (pair 级, 由两轨道在此计算 — 单一事实源)
        if (baseline.valid) {
            meta.baseline.valid = true;
            meta.baseline.convention = "LOS_cross_velocity";
            meta.baseline.perpendicular = baseline.perpBaseline;
            meta.baseline.parallel = baseline.parBaseline;
            meta.baseline.temporal = baseline.temporalBaseline;
        }

        // 配准参数快照 (可追溯性)
        meta.processing.hasRegistration = true;
        meta.processing.registration.coarseMethod = lastCoarseMethod;
        meta.processing.registration.coarseWindowSize = mParams.coarseWindowSize;
        meta.processing.registration.coarseSearchWindow = mParams.coarseSearchWindow;
        meta.processing.registration.fineWindowSize = mParams.fineWindowSize;
        meta.processing.registration.polynomialDegree = mParams.polynomialDegree;
        meta.processing.registration.correlationThreshold = mParams.correlationThreshold;
        meta.processing.registration.resamplingMethod = mParams.resamplingMethod;
        meta.processing.registration.sincWindowSize = mParams.sincWindowSize;

        // 质量: qsar 摘要 + 详细报告外置
        if (!pairQuality.isEmpty()) {
            double sumCorr = 0, sumRmse = 0, sumValid = 0;
            for (const auto& q : pairQuality) {
                sumCorr += q.meanCorrelation;
                sumRmse += q.offsetRmse;
                sumValid += (q.totalPoints > 0)
                    ? static_cast<double>(q.validPoints) / q.totalPoints : 0.0;
            }
            meta.quality.meanCorrelation = sumCorr / pairQuality.size();
            meta.quality.offsetRmse = sumRmse / pairQuality.size();
            meta.quality.validRatio = sumValid / pairQuality.size();
            meta.quality.detailFile = QStringLiteral("registration_quality.json");
        }

        // TOPS 元数据 (canonical): 每子条带 burst 结构 + ESD 修正量
        for (int i = 0; i < pairs.size(); ++i) {
            QsarTopsSwath* sw = nullptr;
            for (auto& s : meta.tops.swaths)
                if (s.name == pairs[i].m.subSwath) { sw = &s; break; }
            if (!sw) {
                QsarTopsSwath ns;
                ns.name = pairs[i].m.subSwath;
                ns.burstCount = pairs[i].m.burstCount;
                ns.linesPerBurst = pairs[i].m.linesPerBurst;
                ns.azimuthFrequency = pairs[i].m.azimuthFrequency;
                for (int b = 0; b < pairs[i].m.burstStartLines.size(); ++b) {
                    QsarTopsBurst t;
                    t.index = b;
                    t.startLine = pairs[i].m.burstStartLines[b];
                    if (b < pairs[i].m.burstAzimuthTimes.size())
                        t.azimuthTime = pairs[i].m.burstAzimuthTimes[b].toString(Qt::ISODate);
                    ns.bursts.append(t);
                }
                meta.tops.swaths.append(ns);
                sw = &meta.tops.swaths.last();
            }
            // ESD 逐 burst 修正: 首个成功 pair 填充 (仅 ESD 残差)
            for (int k = 0; k < okPairIdx.size(); ++k) {
                if (okPairIdx[k] != i) continue;
                for (const auto& br : pairBurstResults[k]) {
                    if (br.burstIndex >= 0 && br.burstIndex < sw->bursts.size()
                        && std::abs(sw->bursts[br.burstIndex].esdCorrection) < 1e-12) {
                        sw->bursts[br.burstIndex].esdCorrection = br.esdShift;
                    }
                }
                break;
            }
            // 辅影像多普勒质心多项式 (annotation dataDcPoly, 按 burst 方位时间最近匹配)
            // 注意: tops bursts 存的是主影像 burst 时间 (qsar 约定), 而 dcEstimate
            // 是辅影像的时间 — 两景相隔 12 天, 必须用辅影像自己的 burst 时间匹配!
            if (!sw->bursts.isEmpty() && sw->bursts[0].dcPoly.isEmpty()) {
                const QString key = sw->name + "/" + pairs[i].m.polarization;
                const SlcAnnotation san = slave->allAnnotations().value(key);
                const auto& sTimes = pairs[i].s.burstAzimuthTimes;
                if (!san.dopplerEstimates.isEmpty() && !sTimes.isEmpty()) {
                    for (int b = 0; b < sw->bursts.size() && b < sTimes.size(); ++b) {
                        if (!sTimes[b].isValid()) continue;
                        const DopplerEstimate* best = nullptr;
                        qint64 bestDt = std::numeric_limits<qint64>::max();
                        for (const auto& de : san.dopplerEstimates) {
                            if (!de.azimuthTime.isValid()) continue;
                            const qint64 dt = qAbs(de.azimuthTime.msecsTo(sTimes[b]));
                            if (dt < bestDt) { bestDt = dt; best = &de; }
                        }
                        if (best && bestDt < 5000 && !best->dataDcPoly.isEmpty()) {
                            sw->bursts[b].dcPoly = best->dataDcPoly;
                            sw->bursts[b].dcT0 = best->t0;
                        }
                    }
                }
            }
        }

        // 处理历史 (结构化)
        {
            QsarStageRecord rec;
            rec.name = QStringLiteral("registration");
            rec.time = QDateTime::currentDateTime().toString(Qt::ISODate);
            rec.softwareVersion = INSAR_VERSION;
            rec.params = QVariantMap{
                {QStringLiteral("level"), processingLevelName(mParams.level)},
                {QStringLiteral("coarseMethod"), lastCoarseMethod},
                {QStringLiteral("resamplingMethod"), mParams.resamplingMethod},
                {QStringLiteral("coarseWindowSize"), mParams.coarseWindowSize},
                {QStringLiteral("fineWindowSize"), mParams.fineWindowSize},
                {QStringLiteral("polynomialDegree"), mParams.polynomialDegree},
                {QStringLiteral("succeeded"), succeeded},
                {QStringLiteral("total"), static_cast<int>(pairs.size())}
            };
            qsar.history.append(rec);
        }
        qsar.stages << QStringLiteral("registration");

        QString qsarDir;
        for (int i = 0; i < pairs.size(); ++i) {
            QsarBand b;
            QString sw = pairs[i].m.subSwath, pol = pairs[i].m.polarization;
            b.subSwath = sw; b.polarization = pol;
            // 输出路径
            QString pn = QStringLiteral("%1of%2_%3_%4").arg(i+1).arg(pairs.size()).arg(sw).arg(pol);
            QString op = registration.path() + "/" + prefix + "_" + pn + "_reg.tif";
            // rasterSize 在 Sentinel1Product 中未填充, 从输出文件获取真实尺寸
            { GdalSlcReader rd; if (rd.open(op)) { b.width = rd.width(); b.height = rd.height(); rd.close(); } }
            b.file = QFileInfo(op).fileName();
            b.layerType = "amplitude";
            b.defaultVisible = true;  // 注册结果自动加载到画布
            // 写入 burst 元数据 → IfgGenerator 的 TOPSAR deburst 路径需要
            b.burstCount        = pairs[i].m.burstCount;
            b.linesPerBurst     = pairs[i].m.linesPerBurst;
            b.burstStartLines   = pairs[i].m.burstStartLines;
            b.burstAzimuthTimes = pairs[i].m.burstAzimuthTimes;
            b.azimuthFrequency  = pairs[i].m.azimuthFrequency;
            qsar.bands.append(b);
            qsarDir = QFileInfo(op).absolutePath();
        }
        if (!qsarDir.isEmpty()) {
            if(!diagnostics.json.isEmpty() && !diagnostics.save(qsarDir))
                emit progressChanged(99,QStringLiteral("警告：无法写入基线报告 ")+qsarDir);
            // 详细质量报告 (逐 pair 残差/ESD 相位, qsar 只存摘要)
            if (!pairQuality.isEmpty()) {
                QJsonArray pairsArr;
                for (int k = 0; k < okPairIdx.size(); ++k) {
                    const int i = okPairIdx[k];
                    const QualityReport& q = pairQuality[k];
                    QJsonObject po;
                    po["subSwath"] = pairs[i].m.subSwath;
                    po["polarization"] = pairs[i].m.polarization;
                    po["meanCorrelation"] = q.meanCorrelation;
                    po["offsetRmse"] = q.offsetRmse;
                    po["rangeRmse"] = q.rangeRmse;
                    po["aziRmse"] = q.aziRmse;
                    po["polyRangeRmse"] = q.polyRangeRmse;
                    po["polyAziRmse"] = q.polyAziRmse;
                    po["validationStatus"] = q.validationStatus;
                    po["refinementBestPass"] = q.refinementPass;
                    po["amplitudeConverged"] = q.amplitudeConverged;
                    if (q.refinementPass) {
                        po["refinementRangePx"] = q.refinementRange;
                        po["refinementAzimuthPx"] = q.refinementAzimuth;
                    }
                    po["azimuthGeometry"]=q.azimuthGeometry;
                    po["esdLoop"]=q.esdLoop;
                    po["phaseStatus"]=q.phaseStatus;
                    po["verifiedSeams"]=q.phaseSeams;
                    po["seamWarning"]=q.seamWarning;
                    po["offsetTrends"]=q.offsetTrends;
                    po["trendWarning"]=q.trendWarning;
                    po["esdBins"] = q.esdBins;
                    po["esdSupport"] = q.esdSupport;
                    po["esdSupportingSeams"] = q.esdSeams;
                    po["dftRejected"]=q.dftRejected;
                    po["dftAccepted"]=q.dftAccepted; po["dftCandidates"]=q.dftCandidates;
                    po["postEsdSeams"]=q.seamChecks; po["postBurstOffsets"]=q.burstChecks;
                    if(q.postPhaseStd>=0) { po["postPhaseStdRad"]=q.postPhaseStd; po["postAbsPhaseP95Rad"]=q.postPhaseP95; }
                    po["unflattenedCoherenceBlocks8x8"] = q.coherenceBlocks;
                    po["unflattenedCoherenceMedian8x8"] = q.coherenceBlocks ?
                        QJsonValue(q.localCoherenceMedian) : QJsonValue(QJsonValue::Null);
                    po["verifiedBursts"] = q.verifiedBursts;
                    po["esdMaxResidual"] = q.esdDone ? QJsonValue(q.esdMaxResidual) : QJsonValue(QJsonValue::Null);
                    po["validRatio"] = (q.totalPoints > 0)
                        ? static_cast<double>(q.validPoints) / q.totalPoints : 0.0;
                    // ── 验收指标 (残差 mean/std 区分偏差/噪声; 斜率查 range-dependent) ──
                    po["rangeOffsetMean"] = q.rangeOffsetMean;
                    po["rangeOffsetStd"] = q.rangeOffsetStd;
                    po["aziOffsetMean"] = q.aziOffsetMean;
                    po["aziOffsetStd"] = q.aziOffsetStd;
                    po["aziResidualRangeSlope"] = q.aziResidualRangeSlope;
                    po["aziPolyRangeCoeff"] = q.aziPolyRangeCoeff;
                    po["esdDone"] = q.esdDone;
                    po["resamplingDone"] = q.resamplingDone;
                    po["postCoregResidualRange"] = q.postCoregResidualRange;
                    po["postCoregResidualAzimuth"] = q.postCoregResidualAzimuth;
                    po["postCoregPeakValue"] = q.postCoregPeakValue;
                    po["postCoregWindows"] = q.postCoregWindows;
                    QJsonArray pcRArr, pcAArr, pcPkArr;
                    for (double v : q.postCoregWindowRangeRes) pcRArr.append(v);
                    for (double v : q.postCoregWindowAziRes) pcAArr.append(v);
                    for (double v : q.postCoregWindowPeak) pcPkArr.append(v);
                    po["postCoregWindowRangeRes"] = pcRArr;
                    po["postCoregWindowAziRes"] = pcAArr;
                    po["postCoregWindowPeak"] = pcPkArr;
                    QJsonArray rmseArr;
                    for (double v : q.perBurstRmse) rmseArr.append(v);
                    po["perBurstRmse"] = rmseArr;
                    QJsonArray rRArr;
                    for (double v : q.perBurstRangeRmse) rRArr.append(v);
                    po["perBurstRangeRmse"] = rRArr;
                    QJsonArray rAArr;
                    for (double v : q.perBurstAziRmse) rAArr.append(v);
                    po["perBurstAziRmse"] = rAArr;
                    QJsonArray esdArr;
                    for (double v : q.esdPhaseDeltas) esdArr.append(v);
                    po["esdPhaseDeltas"] = esdArr;
                    pairsArr.append(po);
                }
                QJsonObject root;
                root["productType"] = QStringLiteral("RegistrationQuality");
                root["registrationVersion"]=QStringLiteral(INSAR_VERSION);
                root["masterOrbit"]=pm.audit;
                root["slaveOrbit"]=ps.audit;
                root["demPath"]=demPath;
                root["demCRS"]=terrain.crs;
                if(!demPath.isEmpty())root["terrain"]=terrain.report();
                root["demControlPoints"]=demAudit;
                const auto cross=tops::comparePolarizations(pairsArr);
                root["polarizationChecks"]=cross;
                for (auto check:cross)
                    qDebug()<<"[Polarization]"<<check.toObject()["subSwath"].toString()
                            <<"shared suspects"<<check.toObject()["sharedSuspectBursts"].toArray();
                root["created"] = QDateTime::currentDateTime().toString(Qt::ISODate);
                root["pairs"] = pairsArr;
                provenance::stamp(QDir(qsarDir),root,"RegistrationQuality",mProd,true);
                root["secondarySource"]=sProd;
                root["secondaryRelative"]=QDir(qsarDir).relativeFilePath(sProd);
                try{stage::save(qsarDir + "/registration_quality.json",root);}
                catch(const std::exception& e){
                    mRunning=false;emit errorOccurred(QString::fromUtf8(e.what()));emit finished(false,{});return;
                }
            }
            if(!QsarIO::write(qsarDir + "/" + prefix + ".qsar", qsar)){
                mRunning=false;emit errorOccurred(QStringLiteral("轨道与产品元数据保存失败"));emit finished(false,{});return;
            }
            lastOut = qsarDir + "/" + prefix + ".qsar";
            try{
                auto record=stage::read(lastOut);
                stage::ensure(!record.isEmpty(),lastOut);
                provenance::stamp(QDir(qsarDir),record,"RegisteredSLC",mProd,true);
                record["secondarySource"]=sProd;
                record["secondaryRelative"]=QDir(qsarDir).relativeFilePath(sProd);
                record["report"]="registration_quality.json";
                stage::save(lastOut,record);
            }catch(const std::exception& e){
                mRunning=false;emit errorOccurred(QString::fromUtf8(e.what()));emit finished(false,{});return;
            }
        }
        emit progressChanged(100, QStringLiteral("配准完成 (%1/%2对)").arg(succeeded).arg(pairs.size()));
        registration.setAutoRemove(false);emit finished(true, lastOut);
    } else {
        emit errorOccurred(QStringLiteral("所有波段对配准失败"));
        emit finished(false, {});
    }
    mRunning = false;
}
