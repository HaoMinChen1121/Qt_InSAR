#include "services/Interferometry/MergeContext.h"
#include "products/ProductDirectory.h"
#include "products/Stage.h"
#include "core/Utilities/Version.h"
#include "services/Interferometry/InterferogramServiceImpl.h"
#include "algorithms/Interferometry/PipelineContext.h"
#include "algorithms/Interferometry/steps/IfgGenerator.h"
#include "sensors/Sentinel1/TOPS/TopsarDeburst.h"
#include "sensors/Sentinel1/TOPS/S1Output.h"
#include "io/QSAR/QsarIO.h"
#include "io/SarProductFactory.h"
#include "io/SAFE/SlcAnnotation.h"
#include "io/GeoTIFF/GdalSlcReader.h"

#include <gdal_priv.h>

#include <QDebug>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QMap>
#include <QPair>
#include <QScopedPointer>
#include <QFile>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>
#include <limits>
#include <vector>


InterferogramServiceImpl::InterferogramServiceImpl(QObject* parent)
    : IInterferogramService(parent) {}

void InterferogramServiceImpl::setParams(const InterferogramParams& p) { mParams = p; }
InterferogramParams InterferogramServiceImpl::params() const { return mParams; }
void InterferogramServiceImpl::cancel() { mCancelled = true; }
bool InterferogramServiceImpl::isRunning() const { return mRunning; }

void InterferogramServiceImpl::execute()
{
    if (mRunning.exchange(true)) return;
    mCancelled = false;

    GDALAllRegister();

    if (mParams.masterQsarPath.isEmpty() || mParams.slaveQsarPath.isEmpty()) {
        emit errorOccurred(QStringLiteral("请先选择主影像和辅影像产品"));
        emit finished(false, QString());
        mRunning = false;
        return;
    }

    QsarProduct slaveQsar = QsarIO::read(mParams.slaveQsarPath);
    if (slaveQsar.bands.isEmpty()) {
        emit errorOccurred(QStringLiteral("辅影像QSAR无波段数据\n路径: %1\n原因: %2")
            .arg(mParams.slaveQsarPath, QsarIO::lastError()));
        emit finished(false, QString()); mRunning = false; return;
    }

    // ── 从 registered 产品消费 metadata (schema v2.0) ──
    // 基线由配准阶段计算并落盘 (单一事实源); 用户显式指定非零值时优先
    const ProductMetadata& slaveMeta = slaveQsar.metadata;
    if (slaveMeta.baseline.valid) {
        if (mParams.baselinePerp == 0.0)
            // Legacy scalar topographic formulas expect velocity cross LOS.
            mParams.baselinePerp = (slaveMeta.baseline.convention == "LOS_cross_velocity" ? -1 : 1)
                * slaveMeta.baseline.perpendicular;
        if (mParams.baselinePar == 0.0)
            mParams.baselinePar = slaveMeta.baseline.parallel;
    }

    QsarProduct masterQsar;
    QScopedPointer<ISarProduct> masterProduct;
    if (mParams.masterQsarPath.endsWith(".qsar", Qt::CaseInsensitive)) {
        masterQsar = QsarIO::read(mParams.masterQsarPath);
    } else {
        masterProduct.reset(createSarProduct(mParams.masterQsarPath));
        if (!masterProduct || !masterProduct->open(mParams.masterQsarPath)) {
            emit errorOccurred(QStringLiteral("无法打开主影像产品"));
            emit finished(false, QString()); mRunning = false; return;
        }
        masterQsar.sourceMaster = masterProduct->sensorInfo().missionId;
        mParams.incidenceAngle = masterProduct->sensorInfo().incidenceAngleMid;
        mParams.wavelength = masterProduct->sensorInfo().wavelength;
        mParams.nearRange = masterProduct->sensorInfo().nearRange;
        mParams.rangeSpacing = masterProduct->sensorInfo().rangeSpacing;
        mParams.prf = masterProduct->sensorInfo().prf;
        // 注: 准确基线需辅影像轨道向量 (辅为 .qsar 时无轨道), 由调用方通过 params 传入
        for (const auto& b : masterProduct->bands()) {
            QsarBand qb;
            qb.subSwath = b.subSwath;
            qb.polarization = b.polarization;
            qb.file = b.rasterPath;
            qb.width  = b.rasterSize.width();
            qb.height = b.rasterSize.height();
            qb.burstCount = b.burstCount;
            qb.linesPerBurst = b.linesPerBurst;
            qb.burstStartLines = b.burstStartLines;
            qb.burstAzimuthTimes = b.burstAzimuthTimes;
            qb.azimuthFrequency = b.azimuthFrequency;
            masterQsar.bands.append(qb);
        }
    }

    if (masterQsar.bands.isEmpty()) {
        emit errorOccurred(QStringLiteral("主影像无波段数据"));
        emit finished(false, QString()); mRunning = false; return;
    }

    // 按 subSwath + polarization 配对
    using ifg::BandPair;
    QVector<BandPair> pairs;
    for (const auto& mb : masterQsar.bands) {
        if(mb.subSwath.startsWith("IW")&&!mParams.gridSwaths.isEmpty()&&!mParams.gridSwaths.contains(mb.subSwath))continue;
        for (const auto& sb : slaveQsar.bands) {
            if (mb.subSwath == sb.subSwath && mb.polarization == sb.polarization) {
                pairs.append({mb, sb}); break;
            }
        }
    }
    emit progressChanged(0, QStringLiteral("波段配对: %1对").arg(pairs.size()));

    QString outputDir = mParams.outputDir;
    if (outputDir.isEmpty()) outputDir = QFileInfo(mParams.masterQsarPath).absolutePath();

    QsarProduct qsar;
    qsar.productType = "Interferogram";
    qsar.created = QDateTime::currentDateTime().toString(Qt::ISODate);
    qsar.sourceMaster = mParams.masterProductDisplay;
    qsar.sourceSlave  = mParams.slaveProductDisplay;
    qsar.outputPrefix = mParams.outputPrefix;
    qsar.stages << "ifg";

    // ═══ Product Metadata (schema v2.0, 产品自描述) ═══
    ProductMetadata& meta = qsar.metadata;
    meta.pair.masterId = mParams.masterProductDisplay;
    meta.pair.slaveId  = mParams.slaveProductDisplay;
    meta.pair.slaveTime = slaveMeta.pair.slaveTime;
    if (masterProduct)
        meta.pair.masterTime = masterProduct->sensorInfo().acquisitionStart.toString(Qt::ISODate);
    else if (!masterQsar.bands.isEmpty())
        meta.pair.masterTime = masterQsar.metadata.pair.masterTime;

    // 轨道: 直接继承 registered 产品 (不再回找 XML)
    meta.orbitMaster = slaveMeta.orbitMaster;
    meta.orbitSlave  = slaveMeta.orbitSlave;
    if (meta.orbitMaster.direction.isEmpty() && masterProduct)
        meta.orbitMaster.direction = masterProduct->sensorInfo().orbitDirection;

    // baseline: 消费配准阶段结果 + 补时间基线
    if (slaveMeta.baseline.valid) {
        meta.baseline.valid = true;
        meta.baseline.convention=slaveMeta.baseline.convention;
        meta.baseline.perpendicular = slaveMeta.baseline.perpendicular;
        meta.baseline.parallel = slaveMeta.baseline.parallel;
        meta.baseline.temporal = slaveMeta.baseline.temporal;
        // 兜底: 旧版 computeBaseline 的时间基线有 bug (恒 0), 从 pair 时间重算
        if (meta.baseline.temporal <= 0
            && !meta.pair.masterTime.isEmpty() && !meta.pair.slaveTime.isEmpty()) {
            const QDateTime t0 = QDateTime::fromString(meta.pair.masterTime, Qt::ISODate);
            const QDateTime t1 = QDateTime::fromString(meta.pair.slaveTime, Qt::ISODate);
            if (t0.isValid() && t1.isValid())
                meta.baseline.temporal = qAbs(t0.msecsTo(t1)) / 86400000.0;
        }
    } else {
        meta.baseline.valid = (mParams.baselinePerp != 0.0 || mParams.baselinePar != 0.0);
        meta.baseline.perpendicular = mParams.baselinePerp;
        meta.baseline.parallel = mParams.baselinePar;
        if (!meta.pair.masterTime.isEmpty() && !meta.pair.slaveTime.isEmpty()) {
            const QDateTime t0 = QDateTime::fromString(meta.pair.masterTime, Qt::ISODate);
            const QDateTime t1 = QDateTime::fromString(meta.pair.slaveTime, Qt::ISODate);
            if (t0.isValid() && t1.isValid())
                meta.baseline.temporal = qAbs(t0.msecsTo(t1)) / 86400000.0;
        }
    }

    // 处理参数快照 (多视/像元间距 — 下游解缠窗口/形变直接取用)
    meta.processing.hasInterferogram = true;
    meta.processing.interferogram.rangeLooks = mParams.rangeLooks;
    meta.processing.interferogram.azimuthLooks = mParams.azimuthLooks;
    meta.processing.interferogram.wavelength = mParams.wavelength;
    meta.processing.interferogram.inputRangeSpacing = mParams.rangeSpacing;
    if (!slaveMeta.orbitMaster.stateVectors.isEmpty() && mParams.prf > 0) {
        double v2 = 0;
        for (const auto& o : slaveMeta.orbitMaster.stateVectors)
            v2 += o.vx * o.vx + o.vy * o.vy + o.vz * o.vz;
        v2 /= slaveMeta.orbitMaster.stateVectors.size();
        meta.processing.interferogram.inputAzimuthSpacing = std::sqrt(v2) / mParams.prf;
    }
    meta.processing.interferogram.outputRangeSpacing =
        mParams.rangeSpacing * std::max(1, mParams.rangeLooks);
    meta.processing.interferogram.outputAzimuthSpacing =
        meta.processing.interferogram.inputAzimuthSpacing * std::max(1, mParams.azimuthLooks);

    // 处理历史
    {
        QsarStageRecord rec;
        rec.name = QStringLiteral("interferogram");
        rec.time = QDateTime::currentDateTime().toString(Qt::ISODate);
        rec.softwareVersion = QsarIO::kSoftwareVersion;
        rec.params = QVariantMap{
            {QStringLiteral("rangeLooks"), mParams.rangeLooks},
            {QStringLiteral("azimuthLooks"), mParams.azimuthLooks},
            {QStringLiteral("enableDifferential"), mParams.enableDifferential},
            {QStringLiteral("phaseAlign"), mParams.phaseAlign},
            {QStringLiteral("enableFlatEarth"), mParams.enableFlatEarth},
            {QStringLiteral("enableVisualization"), mParams.enableVisualization},
            // 诊断变体自描述 (2026-08-16 第二十轮: 定位实验可追溯)
            {QStringLiteral("dcMode"),
                qEnvironmentVariableIsSet("INSAR_DC_MODE")
                    ? QString::fromLocal8Bit(qgetenv("INSAR_DC_MODE"))
                    : QStringLiteral("default")},
            {QStringLiteral("seamDebug"),
                qEnvironmentVariableIntValue("INSAR_SEAM_DEBUG") == 1}
        };
        qsar.history.append(rec);
    }

    if (pairs.isEmpty() || masterQsar.bands.first().subSwath.startsWith("IW")) {
        try {
            s1ifg::check(!pairs.isEmpty(),"No matching swath and polarization");
            s1ifg::check(masterProduct && slaveQsar.productType=="RegisteredSLC",
                "Sentinel-1 IW requires original master SLC ZIP/SAFE and RegisteredSLC QSAR");
            auto expected=QDateTime::fromString(slaveMeta.pair.masterTime,Qt::ISODate);
            auto actual=QDateTime::fromString(meta.pair.masterTime,Qt::ISODate);
            s1ifg::check(!actual.isValid() || !expected.isValid() || qAbs(actual.secsTo(expected))<=1,
                "Wrong reference acquisition for registered secondary");
            if(qsar.sourceMaster.isEmpty())qsar.sourceMaster=QFileInfo(mParams.masterQsarPath).completeBaseName();
            if(qsar.sourceSlave.isEmpty())qsar.sourceSlave=QFileInfo(mParams.slaveQsarPath).completeBaseName();
            meta.pair.masterId=qsar.sourceMaster;
            meta.pair.slaveId=slaveMeta.pair.slaveId.isEmpty()?qsar.sourceSlave:slaveMeta.pair.slaveId;
            const auto annotations=masterProduct->allAnnotations();
            QMap<QString,std::vector<s1ifg::Scene>> groups;
            for(const auto& p:pairs){
                const QString sw=p.master.subSwath,pol=p.master.polarization,key=sw+"/"+pol;
                s1ifg::check(annotations.contains(key),"Missing IW master annotation");
                groups[pol].push_back({annotations.value(key),p.master.file,p.slave.file,sw});
            }
            std::vector<s1ifg::Scene> gridScenes;
            QStringList selected;
            for(auto it=groups.cbegin();it!=groups.cend();++it){
                for(const auto& scene:it.value()){
                    gridScenes.push_back(scene);
                    if(!selected.contains(scene.sw))selected<<scene.sw;
                }
            }
            for(const auto& sw:mParams.gridSwaths)if(!selected.contains(sw))
                throw std::runtime_error((QStringLiteral("主辅没有共同子条带 ")+sw).toStdString());
            selected.sort();
            emit progressChanged(0,QStringLiteral("选中子条带 ")+selected.join(", "));
            auto order=groups.keys();
            if(order.removeAll("VV"))order.prepend("VV");
            s1ifg::check(QDir().mkpath(outputDir),"Cannot create output directory");
            productdir::Run run(outputDir,"S1","02_IFG",mParams.masterQsarPath,mParams.slaveQsarPath,order.join("_"));
            s1ifg::check(run.isValid() && QDir().mkpath(run.path()+"/radar") &&
                QDir().mkpath(run.path()+"/geocoded"),"Cannot create output folders");
            QJsonArray results;
            for(int k=0;k<order.size();++k){
                const auto pol=order[k];
                results.append(s1ifg::process(groups[pol],gridScenes,pol,run.path(),qsar,mParams,
                    [&](int pct,const QString& detail){
                        s1ifg::check(!mCancelled,"Cancelled");
                        emit progressChanged((k*100+pct)/order.size(),pol+" "+detail);
                    }));
            }
            s1ifg::check(!mCancelled,"Cancelled");
            const auto outputGrid=results.at(0).toObject()["outputGrid"].toObject();
            for(auto entry:results)s1ifg::check(entry.toObject()["outputGrid"].toObject()==outputGrid,
                "各极化输出格网不一致，请确认参考栅格在处理期间未变更");
            qsar.stages<<"deburst"<<"merge"<<"geocode";
            auto& rec=qsar.history.last();
            rec.softwareVersion=INSAR_VERSION;
            rec.params.remove("phaseAlign");rec.params.remove("dcMode");rec.params.remove("seamDebug");
            rec.params.insert("demPath",mParams.demPath);
            rec.params.insert("gridMode",mParams.gridMode);
            rec.params.insert("selectedSwaths",QJsonArray::fromStringList(selected));
            rec.params.insert("prefilter",mParams.prefilter);
            if(mParams.prefilter)rec.params.insert("goldsteinAlpha",0.6);
            rec.params.insert("coherenceWindow",5);
            meta.quality.detailFile="ifg_geometry.json";
            s1ifg::saveReport(run.path()+"/"+meta.quality.detailFile,{{"products",results}});
            auto prefix=QFileInfo(mParams.outputPrefix).fileName();
            if(prefix.isEmpty())prefix="interferogram";
            auto path=run.path()+"/"+prefix+".qsar";
            s1ifg::check(QsarIO::write(path,qsar),"Cannot save interferogram QSAR");
            auto manifest=stage::read(path);
            auto report=stage::read(run.filePath("ifg_geometry.json"));
            s1ifg::check(!manifest.isEmpty()&&!report.isEmpty(),"Cannot read product metadata");
            for(auto obj:{&manifest,&report}){
                provenance::stamp(QDir(run.path()),*obj,"Interferogram",mParams.slaveQsarPath,false);
                obj->insert("outputGrid",outputGrid);
                obj->insert("selectedSwaths",QJsonArray::fromStringList(selected));
                const double hz=groups[order.first()].front().xml.radarFrequency;
                obj->insert("observation",QJsonObject{
                    {"sensor",masterProduct->sensorInfo().missionId},{"masterTime",meta.pair.masterTime},
                    {"slaveTime",meta.pair.slaveTime},{"frequencyHz",hz},{"wavelengthM",299792458.0/hz},
                    {"order","master*conj(slave)"},{"flatEarthRemoved",mParams.enableFlatEarth},
                    {"topographicPhaseRemoved",mParams.enableDifferential},{"origin","S1 IW annotation"}});
                obj->insert("masterSource",mParams.masterQsarPath);
                obj->insert("masterRelative",QDir(run.path()).relativeFilePath(mParams.masterQsarPath));
                obj->insert("secondarySource",mParams.slaveQsarPath);
                obj->insert("secondaryRelative",QDir(run.path()).relativeFilePath(mParams.slaveQsarPath));
            }
            manifest["report"]="ifg_geometry.json";
            stage::save(run.filePath("ifg_geometry.json"),report);
            stage::save(path,manifest);
            run.setAutoRemove(false);
            mRunning=false;
            emit progressChanged(100,QStringLiteral("IW 干涉与地理编码完成"));
            emit finished(true,path);
        } catch(const std::exception& e) {
            mRunning=false;
            emit errorOccurred(QString::fromUtf8(e.what()));
            emit finished(false,QString());
        }
        return;
    }

    // 准备子目录
    productdir::Run legacy(outputDir,"S1","02_IFG",mParams.masterQsarPath,mParams.slaveQsarPath);
    if(!legacy.isValid()){mRunning=false;emit errorOccurred("无法创建干涉目录");emit finished(false,{});return;}
    outputDir=legacy.path();
    QString deburstDir = outputDir + "/deburst";
    QString flatDir = outputDir + "/flat";
    QString diffDir = outputDir + "/diff";
    QDir().mkpath(deburstDir);
    QDir().mkpath(deburstDir + "/.tmp");   // 临时 burst 块 (deburst 后删除)
    QDir().mkpath(flatDir);
    QDir().mkpath(diffDir);

    int succeeded = 0;
    for (int i = 0; i < pairs.size(); ++i) {
        if (mCancelled) break;

        QString sw = pairs[i].master.subSwath;
        QString pol = pairs[i].master.polarization;
        QString pairName = QStringLiteral("%1_%2").arg(sw).arg(pol);
        int basePct = i * 100 / pairs.size();
        emit progressChanged(basePct, QStringLiteral("处理 %1/%2: %3").arg(i+1).arg(pairs.size()).arg(pairName));

        // 构建 PipelineContext
        IfgPipelineContext ctx;
        ctx.params     = &mParams;
        if (masterProduct)
            ctx.masterSensorInfo = masterProduct->sensorInfo();
        ctx.masterPath = pairs[i].master.file;
        ctx.slavePath  = pairs[i].slave.file;
        // 提取 master ZIP 路径 + entry (供 SentinelDataReader 使用)
        {
            QString p = pairs[i].master.file;
            if (p.startsWith("/vsizip/")) {
                QString inner = p.mid(8);
                int zipEnd = inner.indexOf(".zip/", 0, Qt::CaseInsensitive);
                if (zipEnd >= 0) {
                    ctx.masterZip   = inner.left(zipEnd + 4);
                    ctx.masterEntry = inner.mid(zipEnd + 5);
                }
            }
        }
        ctx.width      = pairs[i].master.width;
        ctx.height     = pairs[i].master.height;
        ctx.burstInfo  = &pairs[i].slave;
        ctx.masterBurstInfo = &pairs[i].master;   // deburst 方位校正 t_ref 来源
        ctx.deburstOutputBase = deburstDir + "/" + pairName;
        ctx.burstBlockBase    = deburstDir + "/.tmp/" + pairName;
        ctx.azimuthRampCorrectionSign = mParams.azimuthRampCorrectionSign;

        // master k_t (方位调频率): 逐 band annotation 值, 缺失时轨道估算
        ctx.azimuthFmRate = 0.0;
        ctx.masterNearRange = 0.0;
        ctx.masterRangeSpacing = 0.0;
        if (masterProduct) {
            for (const auto& b : masterProduct->bands()) {
                if (b.subSwath == sw && b.polarization == pol) {
                    ctx.azimuthFmRate = b.azimuthFmRate;
                    ctx.masterNearRange = b.nearRange;
                    ctx.masterRangeSpacing = b.rangeSpacing;
                    if (std::abs(ctx.azimuthFmRate) < 1e-9) {
                        // 回退: kt ≈ −2·Vr²/(λ·R0)
                        const auto ov = slaveMeta.orbitMaster.stateVectors.isEmpty() ? masterProduct->orbitStateVectors() : slaveMeta.orbitMaster.stateVectors.toList();
                        double v2 = 0; int nv = 0;
                        for (const auto& o : ov) {
                            v2 += o.vx * o.vx + o.vy * o.vy + o.vz * o.vz;
                            ++nv;
                        }
                        if (nv > 0) {
                            v2 /= nv;
                            double lambda = mParams.wavelength > 0
                                ? mParams.wavelength : 0.05546576;
                            double r0 = b.nearRange
                                + b.rasterSize.width() / 2.0 * b.rangeSpacing;
                            if (lambda > 0 && r0 > 0)
                                ctx.azimuthFmRate = -2.0 * v2 / (lambda * r0);
                        }
                    }
                    break;
                }
            }
        }
        if (std::abs(ctx.azimuthFmRate) < 1e-9)
            qWarning() << "[Ifg] master k_t unavailable for" << pairName
                       << "(方位校正将跳过; master 为 .qsar 时属预期)";

        // ── 解析差分多普勒 (annotation dataDcPoly): master 从原始产品 annotation,
        //    slave 从 registered qsar metadata.tops (配准阶段落盘) ──
        {
            if (masterProduct) {
                const SlcAnnotation man =
                    masterProduct->allAnnotations().value(sw + "/" + pol);
                if (!man.dopplerEstimates.isEmpty()) {
                    const auto& mTimes = pairs[i].master.burstAzimuthTimes;
                    for (int b = 0; b < mTimes.size(); ++b) {
                        const DopplerEstimate* best = nullptr;
                        qint64 bestDt = std::numeric_limits<qint64>::max();
                        for (const auto& de : man.dopplerEstimates) {
                            if (!de.azimuthTime.isValid()) continue;
                            const qint64 dt = qAbs(de.azimuthTime.msecsTo(mTimes[b]));
                            if (dt < bestDt) { bestDt = dt; best = &de; }
                        }
                        if (best && bestDt < 5000 && !best->dataDcPoly.isEmpty()) {
                            ctx.masterDcPoly.append(best->dataDcPoly);
                            ctx.masterDcT0.append(best->t0);
                        } else {
                            ctx.masterDcPoly.append(QVector<double>());
                            ctx.masterDcT0.append(0.0);
                        }
                    }
                }
            }
            for (const auto& s : slaveQsar.metadata.tops.swaths) {
                if (s.name != sw) continue;
                for (const auto& tb : s.bursts) {
                    ctx.slaveDcPoly.append(tb.dcPoly);
                    ctx.slaveDcT0.append(tb.dcT0);
                }
                break;
            }
        }

        ctx.outputBand.subSwath = sw;
        ctx.outputBand.polarization = pol;
        ctx.outputBand.width  = mParams.rangeLooks > 0 ? pairs[i].master.width / mParams.rangeLooks : pairs[i].master.width;
        ctx.outputBand.height = mParams.azimuthLooks > 0 ? pairs[i].master.height / mParams.azimuthLooks : pairs[i].master.height;

        // ── 构建步骤链 (Stage 2: 逐对只做干涉+deburst; flat/topo 移到合并产品) ──
        QVector<IIfgStep*> steps;
        steps << new IfgGenerator;
        if (pairs[i].slave.burstCount >= 1)
            steps << new TopsarDeburst;

        bool pairOk = true;
        for (int si = 0; si < steps.size(); ++si) {
            if (mCancelled) { pairOk = false; break; }
            IIfgStep* step = steps[si];
            int stepPct = basePct + (si + 1) * (100 / pairs.size()) / (steps.size() + 1);
            emit progressChanged(stepPct, pairName + QStringLiteral(": %1").arg(step->name()));

            if (!step->execute(ctx)) {
                qWarning() << "[Ifg]" << step->name() << "failed:" << pairName
                           << "-" << ctx.errorMessage;
                pairOk = false;
                break;
            }
        }

        qDeleteAll(steps);

        if (!pairOk) continue;

        // 写入 QSAR 波段信息
        QsarBand qb = ctx.outputBand;
        qb.file = QStringLiteral("deburst/%1_ifg.tif").arg(pairName);
        qb.ifgFile  = qb.file;
        qb.cohFile  = QStringLiteral("deburst/%1_coh.tif").arg(pairName);
        qb.phaseFile = QStringLiteral("deburst/%1_phase.tif").arg(pairName);
        qb.layerType = "ifg";
        qb.defaultVisible = false;  // 复数干涉图不自动加载

        // 更新实际输出尺寸
        {
            GdalSlcReader dimRdr;
            if (dimRdr.open(deburstDir + "/" + pairName + "_ifg.tif")) {
                qb.width = dimRdr.width();
                qb.height = dimRdr.height();
                dimRdr.close();
            }
        }

        qsar.bands.append(qb);
        // 相位图层 (中间体, 默认不加载 — 可见产品为合并后的 merge 图层)
        QsarBand qbPhase;
        qbPhase.subSwath = sw; qbPhase.polarization = pol;
        qbPhase.file = QStringLiteral("deburst/%1_phase.tif").arg(pairName);
        qbPhase.phaseFile = qbPhase.file;
        qbPhase.layerType = "phase";
        qbPhase.defaultVisible = false;
        qsar.bands.append(qbPhase);
        // 相干图层 (中间体, 默认不加载)
        QsarBand qbCoh;
        qbCoh.subSwath = sw; qbCoh.polarization = pol;
        qbCoh.file = QStringLiteral("deburst/%1_coh.tif").arg(pairName);
        qbCoh.cohFile = qbCoh.file;
        qbCoh.layerType = "coherence";
        qbCoh.defaultVisible = false;
        qsar.bands.append(qbCoh);
        ++succeeded;
        emit progressChanged((i + 1) * 100 / pairs.size(), QStringLiteral("完成 %1/%2").arg(i+1).arg(pairs.size()));
    }

    mergeLegacy({qsar, slaveMeta, masterProduct.data(), pairs, legacy, succeeded});
}
