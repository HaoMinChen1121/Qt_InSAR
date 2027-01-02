#include "products/ProductDirectory.h"
#include "products/Stage.h"
#include "core/Utilities/Version.h"
#include "services/Interferometry/InterferogramServiceImpl.h"
#include "services/Interferometry/PipelineContext.h"
#include "algorithms/Interferometry/steps/IfgGenerator.h"
#include "sensors/Sentinel1/TOPS/TopsarDeburst.h"
#include "algorithms/Interferometry/steps/FlatEarthRemover.h"
#include "algorithms/Interferometry/steps/TopoPhaseRemover.h"
#include "algorithms/Interferometry/steps/GoldsteinFilterStep.h"
#include "algorithms/Coherence/CoherenceEstimator.h"
#include "algorithms/Interferometry/steps/IWMerger.h"
#include "algorithms/Interferometry/steps/GeomTable.h"
#include "algorithms/Interferometry/steps/PhaseVisualizer.h"
#include "sensors/Sentinel1/TOPS/S1Output.h"
#include <QTemporaryDir>
#include "io/QSAR/QsarIO.h"
#include "io/SarProductFactory.h"
#include "io/SAFE/SlcAnnotation.h"
#include "algorithms/Interferometry/BaselineEstimator.h"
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

namespace {

// 从合并产品按列切片生成逐 IW 兼容输出 (legacyPerIwOutputs, 设计 §10)
bool sliceColumns(const QString& srcPath, const QString& dstPath,
                  int col0, int nCols)
{
    if (srcPath.isEmpty() || nCols <= 0) return false;
    GDALDatasetH src = GDALOpen(srcPath.toUtf8().constData(), GA_ReadOnly);
    if (!src) return false;
    GDALRasterBandH sb = GDALGetRasterBand(src, 1);
    const int h = GDALGetRasterYSize(src);
    const GDALDataType dt = GDALGetRasterDataType(sb);

    GDALDriverH drv = GDALGetDriverByName("GTiff");
    GDALDatasetH dst = GDALCreate(drv, dstPath.toUtf8().constData(), nCols, h, 1, dt, nullptr);
    if (!dst) { GDALClose(src); return false; }
    double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    GDALSetGeoTransform(dst, gt);

    const int pxlSize = GDALGetDataTypeSize(dt) / 8;
    std::vector<char> buf(static_cast<size_t>(nCols) * pxlSize);
    for (int r = 0; r < h; ++r) {
        GDALRasterIO(sb, GF_Read, col0, r, nCols, 1, buf.data(), nCols, 1, dt, 0, 0);
        GDALRasterIO(GDALGetRasterBand(dst, 1), GF_Write, 0, r, nCols, 1, buf.data(), nCols, 1, dt, 0, 0);
    }
    GDALClose(dst);
    GDALClose(src);
    qDebug() << "[Ifg] legacy slice" << col0 << "+" << nCols << "->" << dstPath;
    return true;
}

// 相干图统计: 均值 (coh>0.01) + 有效像素占比 (quality 报告用)
bool coherenceStats(const QString& path, double* meanCoh, double* validRatio)
{
    GDALDatasetH h = GDALOpen(path.toUtf8().constData(), GA_ReadOnly);
    if (!h) return false;
    GDALRasterBandH b = GDALGetRasterBand(h, 1);
    const int w = GDALGetRasterXSize(h), hh = GDALGetRasterYSize(h);
    std::vector<float> buf(static_cast<size_t>(w));
    double sum = 0; long long n = 0, v = 0;
    for (int r = 0; r < hh; ++r) {
        GDALRasterIO(b, GF_Read, 0, r, w, 1, buf.data(), w, 1, GDT_Float32, 0, 0);
        for (int c = 0; c < w; ++c) {
            const float x = buf[c];
            if (x > 0.01f) { sum += x; ++n; }
            if (x > 0.005f) ++v;
        }
    }
    GDALClose(h);
    if (meanCoh) *meanCoh = n > 0 ? sum / n : 0.0;
    if (validRatio) *validRatio = (w > 0 && hh > 0)
        ? static_cast<double>(v) / (static_cast<long long>(w) * hh) : 0.0;
    return true;
}

} // namespace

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
    struct BandPair { QsarBand master, slave; };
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

    // ═══ IW Merge: 同极化 IW1+IW2+IW3 拼接为宽幅产品 ═══
    // 质量聚合 (逐极化 → 产品级摘要 + quality/quality.json 详细报告)
    double aggMeanCoh = 0, aggValidRatio = 0;
    double aggRawMeanCoh = 0;
    int aggPolCount = 0, aggRawPolCount = 0;
    QJsonObject qualityRoot;
    qualityRoot["productType"] = QStringLiteral("Quality");
    qualityRoot["created"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    QJsonArray polQualArr;

    if (succeeded > 0) {
        QDir().mkpath(outputDir + "/merge");
        // 收集 per-IW 输出路径和尺寸, 按极化分组
        struct IwOut { QString swath; int w, h; };
        QMap<QString, QVector<QPair<QString, IwOut>>> byPol;  // pol → [(pairName, IwOut)]
        for (int i = 0; i < pairs.size(); ++i) {
            QString sw = pairs[i].master.subSwath;
            QString pol = pairs[i].master.polarization;
            QString name = QStringLiteral("%1_%2").arg(sw).arg(pol);
            // 从已生成的 ifg 文件获取尺寸
            QString ifgPath = deburstDir + "/" + name + "_ifg.tif";
            GdalSlcReader dimRdr;
            IwOut io; io.swath = sw;
            if (dimRdr.open(ifgPath)) { io.w = dimRdr.width(); io.h = dimRdr.height(); dimRdr.close(); }
            else continue;
            byPol[pol].append({name, io});
        }
        for (auto it = byPol.begin(); it != byPol.end(); ++it) {
            QString pol = it.key();
            auto& iwList = it.value();
            if (iwList.size() < 1) continue;  // 至少 1 个 IW (单 burst 实验也走全链)
            // 按 IW1→IW2→IW3 排序
            std::sort(iwList.begin(), iwList.end(),
                [](const auto& a, const auto& b) { return a.second.swath < b.second.swath; });

            QVector<QString> phaseFiles, cohFiles, ifgFiles;
            QVector<IWMerger::IwMeta> metas;
            QDateTime tRef;   // 首个子条带的首 burst 方位时间 (方位对齐参考)
            for (auto& iw : iwList) {
                QString base = deburstDir + "/" + iw.first;
                phaseFiles.append(base + "_phase.tif");
                cohFiles.append(base + "_coh.tif");
                ifgFiles.append(base + "_ifg.tif");
                IWMerger::IwMeta m;
                m.swath = iw.second.swath;
                m.width = iw.second.w;
                m.height = iw.second.h;
                m.rangeLooks = mParams.rangeLooks;
                // 从 master 产品获取 per-swath range 参数 + 方位时间
                m.nearRange = 0; m.rangeSpacing = 0.0;
                if (masterProduct) {
                    for (const auto& b : masterProduct->bands()) {
                        if (b.subSwath == iw.second.swath) {
                            m.nearRange = b.nearRange;
                            m.rangeSpacing = b.rangeSpacing > 0 ? b.rangeSpacing : 0.0;
                            m.fullResWidth = b.rasterSize.width();
                            // 子条带间方位对齐: 用首 burst 方位时间差
                            if (!b.burstAzimuthTimes.isEmpty()) {
                                if (tRef.isNull())
                                    tRef = b.burstAzimuthTimes.first();
                                double prf = b.azimuthFrequency > 0
                                    ? b.azimuthFrequency : mParams.prf;
                                double dt = tRef.msecsTo(
                                    b.burstAzimuthTimes.first()) / 1000.0;
                                int azLooks = mParams.azimuthLooks > 0
                                    ? mParams.azimuthLooks : 1;
                                m.azimuthOffset = static_cast<int>(
                                    std::lround(dt * prf / azLooks));
                            }
                            break;
                        }
                    }
                }
                metas.append(m);
            }
            // 偏移归一化 ≥ 0
            {
                int minOff = std::numeric_limits<int>::max();
                for (const auto& m : metas)
                    minOff = std::min(minOff, m.azimuthOffset);
                for (auto& m : metas)
                    m.azimuthOffset -= minOff;
            }
            // ── 缝方位残余偏移估计 (数据驱动) ──
            // 首 burst 时间差计算的固定偏移有残余误差 (拼接处纹理纵向错位),
            // 用重叠区相位列平均剖面圆相关实测校正
            {
                int trim = 0;   // 与 IWMerger 相同的重叠裁剪 (输出列)
                for (int i = 0; i < metas.size() - 1; ++i) {
                    int fullW = metas[i].fullResWidth > 0
                        ? metas[i].fullResWidth
                        : metas[i].width * std::max(1, metas[i].rangeLooks);
                    double leftFar = metas[i].nearRange + fullW * metas[i].rangeSpacing;
                    double rightNear = metas[i + 1].nearRange;
                    double overlap = leftFar - rightNear;
                    if (overlap > 0) {
                        double avgSp = (metas[i].rangeSpacing + metas[i + 1].rangeSpacing) / 2.0;
                        if (avgSp > 0) {
                            int fullRes = static_cast<int>(overlap / avgSp + 0.5);
                            int rg = std::max(1, metas[i].rangeLooks);
                            trim = std::max(1, (fullRes + rg / 2) / rg);
                        }
                    }
                    if (trim <= 0) trim = 50;
                }
                for (int i = 0; i < metas.size() - 1; ++i) {
                    int shift = 0; double peak = 0;
                    if (IWMerger::estimateSeamAzimuthShift(
                            ifgFiles[i], ifgFiles[i + 1],
                            metas[i].width, metas[i].height,
                            metas[i + 1].width, metas[i + 1].height,
                            trim, 12, &shift, &peak)) {
                        if (std::abs(shift) <= 8 && peak > 0.3) {
                            metas[i + 1].azimuthOffset += shift;
                            qDebug() << "[IWMerge] seam" << i << "->" << (i + 1)
                                     << "azimuth shift =" << shift << "rows (ampCorr="
                                     << QString::number(peak, 'f', 3) << ")";
                        } else {
                            qDebug() << "[IWMerge] seam" << i << "->" << (i + 1)
                                     << "azimuth shift rejected (shift=" << shift
                                     << " ampCorr=" << QString::number(peak, 'f', 3) << ")";
                        }
                    }
                }
            }
            QString mergeBase = outputDir + "/merge/S1_" + pol;
            emit progressChanged(95, QStringLiteral("IW Merge %1...").arg(pol));
            QVector<IWMerger::SeamAlignStat> seamStats;
            if (iwList.size() == 1) {
                // 单 IW (单 burst 实验): deburst 输出直接作为 merge 产品 —
                // 无拼接/对齐/裁剪, 下游 flat/topo/coh/可视化全链零改动复用
                const QString srcBase = deburstDir + "/" + iwList[0].first;
                auto copyAs = [](const QString& src, const QString& dst) {
                    if (QFile::exists(dst)) QFile::remove(dst);
                    return QFile::copy(src, dst);
                };
                if (!copyAs(srcBase + "_ifg.tif", mergeBase + "_ifg.tif")
                    || !copyAs(srcBase + "_phase.tif", mergeBase + "_phase.tif")
                    || !copyAs(srcBase + "_coh.tif", mergeBase + "_coh.tif")) {
                    qWarning() << "[Ifg] single-IW merge copy failed for" << pol;
                    continue;
                }
                qDebug() << "[IWMerge] single IW passthrough:" << srcBase
                         << "->" << mergeBase;
            } else {
                IWMerger::mergePhase(phaseFiles, cohFiles, metas, mergeBase + "_phase.tif",
                                     mParams.phaseAlign, &seamStats);
                IWMerger::mergeCoherence(cohFiles, metas, mergeBase + "_coh.tif");
                IWMerger::mergeComplex(ifgFiles, cohFiles, phaseFiles, metas,
                                       mergeBase + "_ifg.tif", mParams.phaseAlign);
            }

            // 合并方位裁剪量 (merge 行 r ↔ IW1 deburst 行 r + cropTop)
            int cropTop = 0;
            for (const auto& m : metas)
                cropTop = std::max(cropTop, m.azimuthOffset);

            // ── 质量统计 (逐极化 → quality.json; coh 数值在新相干产品生成后填充) ──
            QJsonObject polQ;
            polQ["polarization"] = pol;
            {
                QJsonArray iwSeams;
                for (int s = 0; s < seamStats.size() && s + 1 < metas.size(); ++s) {
                    QJsonObject so;
                    so["left"] = metas[s].swath;
                    so["right"] = metas[s + 1].swath;
                    so["phaseJumpRad"] = seamStats[s].phaseJumpRad;
                    so["slopeRadPerCol"] = seamStats[s].slopeRadPerCol;
                    so["meanCoh"] = seamStats[s].meanCoh;
                    so["r2"] = seamStats[s].r2;
                    so["ok"] = seamStats[s].ok;
                    iwSeams.append(so);
                }
                polQ["iwSeams"] = iwSeams;
                QJsonArray burstSeams;
                for (auto& iw : iwList) {
                    const QString seamPath = deburstDir + "/" + iw.first + "_seam.json";
                    QFile sf(seamPath);
                    if (sf.open(QIODevice::ReadOnly)) {
                        QJsonDocument d = QJsonDocument::fromJson(sf.readAll());
                        sf.close();
                        QJsonObject so;
                        so["subSwath"] = iw.second.swath;
                        so["burstSeams"] = d.object()[QStringLiteral("burstSeams")].toArray();
                        burstSeams.append(so);
                    }
                }
                polQ["burstSeams"] = burstSeams;
            }

            // ── Stage 2: 几何表 (逐列 R/θ) + 合并产品上去平地/差分 ──
            GeomTable geomTable;
            {
                GdalSlcReader dimRdr;
                if (dimRdr.open(mergeBase + "_ifg.tif")) {
                    geomTable.width = dimRdr.width();
                    dimRdr.close();
                }
            }
            {
                int trim = 0;   // 与 IWMerger 相同的重叠裁剪 (输出列)
                for (int i = 0; i < metas.size() - 1; ++i) {
                    int fullW = metas[i].fullResWidth > 0
                        ? metas[i].fullResWidth
                        : metas[i].width * std::max(1, metas[i].rangeLooks);
                    double leftFar = metas[i].nearRange + fullW * metas[i].rangeSpacing;
                    double rightNear = metas[i + 1].nearRange;
                    double overlap = leftFar - rightNear;
                    if (overlap > 0) {
                        double avgSp = (metas[i].rangeSpacing + metas[i + 1].rangeSpacing) / 2.0;
                        if (avgSp > 0) {
                            int fullRes = static_cast<int>(overlap / avgSp + 0.5);
                            int rg = std::max(1, metas[i].rangeLooks);
                            trim = std::max(1, (fullRes + rg / 2) / rg);
                        }
                    }
                    if (trim <= 0) trim = 50;
                }
                int cumCol = 0;
                for (int i = 0; i < metas.size(); ++i) {
                    SwathGeom g;
                    g.name = metas[i].swath;
                    g.startCol = cumCol;
                    // 与 IWMerger 一致: 重叠区两侧都裁剪 (滚降带移除)
                    const int trimLeft = (i > 0 ? trim : 0);
                    const int trimRight = (i < metas.size() - 1 ? trim : 0);
                    g.width = metas[i].width - trimLeft - trimRight;
                    g.nearRange = metas[i].nearRange
                        + trimLeft * metas[i].rangeSpacing
                          * std::max(1, metas[i].rangeLooks);
                    g.rangeSpacing = metas[i].rangeSpacing
                        * std::max(1, metas[i].rangeLooks);   // 输出列间距
                    cumCol += g.width;
                    geomTable.swaths.append(g);
                }
            }
            geomTable.save(mergeBase + "_geom.json");

            // ── 几何摘要 (qsar 只存摘要, 完整表在 geom json) ──
            if (meta.geometry.model.isEmpty() && !geomTable.swaths.isEmpty()) {
                meta.geometry.model = QStringLiteral("geom_table");
                meta.geometry.file = QStringLiteral("merge/S1_%1_geom.json").arg(pol);
                meta.geometry.nearRange = geomTable.swaths.first().nearRange;
                const auto& last = geomTable.swaths.last();
                meta.geometry.farRange = last.nearRange + last.width * last.rangeSpacing;
                double incMin = 1e9, incMax = -1e9;
                for (int c = 0; c < geomTable.width; c += qMax(1, geomTable.width / 200)) {
                    double R = 0, th = 0;
                    if (geomTable.colGeometry(c, &R, &th)) {
                        incMin = std::min(incMin, th);
                        incMax = std::max(incMax, th);
                    }
                }
                if (incMax >= incMin) {
                    meta.geometry.incMin = incMin;
                    meta.geometry.incMax = incMax;
                }
                // 模糊高: H_amb = λ·R·sinθ / (2·|B⊥|) (中点列, 与 GeomTable 几何模型一致)
                if (meta.baseline.valid && std::abs(meta.baseline.perpendicular) > 1e-6) {
                    double R = 0, th = 0;
                    if (geomTable.colGeometry(geomTable.width / 2, &R, &th)
                        && meta.processing.interferogram.wavelength > 0) {
                        meta.baseline.ambiguityHeight =
                            meta.processing.interferogram.wavelength * R * std::sin(th)
                            / (2.0 * std::abs(meta.baseline.perpendicular));
                    }
                }
            }

            IfgPipelineContext fctx;
            fctx.params = &mParams;
            if (masterProduct)
                fctx.masterSensorInfo = masterProduct->sensorInfo();
            fctx.mergeOutputBase = mergeBase;
            fctx.geomTablePath   = mergeBase + "_geom.json";
            fctx.flatOutputBase  = flatDir + "/S1_" + pol;
            fctx.diffOutputBase  = diffDir + "/S1_" + pol;
            fctx.visualizationOutputBase = outputDir + "/visualization/S1_" + pol;
            fctx.outputBand.subSwath = "IW";
            fctx.outputBand.polarization = pol;
            // 零多普勒定位上下文 (TopoPhaseRemover 地形去除)
            fctx.mergeTimeRef = tRef;
            fctx.mergeRow0Offset = cropTop;
            fctx.masterOrbit = slaveMeta.orbitMaster.stateVectors.toList();
            if (fctx.masterOrbit.isEmpty() && masterProduct)
                fctx.masterOrbit = masterProduct->orbitStateVectors();
            // IW1 优先 (整景); 单 burst 实验 (仅 IW2) 回退到该极化任意波段
            for (int i = 0; i < pairs.size(); ++i) {
                if (pairs[i].master.subSwath == QStringLiteral("IW1")
                    && pairs[i].master.polarization == pol) {
                    fctx.masterBandInfo = &pairs[i].master;
                    fctx.masterPrf = pairs[i].master.azimuthFrequency > 0
                        ? pairs[i].master.azimuthFrequency : mParams.prf;
                    break;
                }
            }
            if (!fctx.masterBandInfo) {
                for (int i = 0; i < pairs.size(); ++i) {
                    if (pairs[i].master.polarization == pol) {
                        fctx.masterBandInfo = &pairs[i].master;
                        fctx.masterPrf = pairs[i].master.azimuthFrequency > 0
                            ? pairs[i].master.azimuthFrequency : mParams.prf;
                        break;
                    }
                }
            }

            bool mergedOk = true;
            if (mParams.enableFlatEarth) {
                FlatEarthRemover flatStep;
                if (!flatStep.execute(fctx)) {
                    qWarning() << "[Ifg] FlatEarth (merged) failed:" << fctx.errorMessage;
                    mergedOk = false;
                } else if (!qsar.stages.contains("flat")) {
                    qsar.stages << "flat";
                }
            }
            if (mergedOk && mParams.enableDifferential && !mParams.demPath.isEmpty()) {
                TopoPhaseRemover topoStep;
                if (!topoStep.execute(fctx)) {
                    qWarning() << "[Ifg] TopoPhase (merged) failed:" << fctx.errorMessage;
                    // 地形去除失败在进度栏可见 (DEM 不覆盖/轨道缺失是常见配置问题)
                    emit progressChanged(90, QStringLiteral("%1: 地形去除失败 — %2")
                        .arg(pol).arg(fctx.errorMessage));
                    mergedOk = false;
                } else if (!qsar.stages.contains("diff")) {
                    qsar.stages << "diff";
                }
            }

            // ── 相干双口径: raw (滤波前, 配准健康直接读数) → Goldstein → filtered ──
            // filtered coh 在去地形/滤波后产品上估计 (与 ASF corr.tif 同口径),
            // 覆盖 merge/S1_POL_coh.tif; raw coh 写 merge/S1_POL_coh_raw.tif
            // (滤波会平滑噪声使 γ̂ 上偏 — raw 口径才是配准质量的诚实指标)
            if (mergedOk && mParams.enableFlatEarth) {
                const QString diffFull = fctx.diffOutputBase + "_diff.tif";
                fctx.filteredIfgPath = QFileInfo::exists(diffFull)
                    ? diffFull : fctx.flatSourcePath;
                CoherenceEstimator rawCohStep;
                rawCohStep.outputPathOverride = mergeBase + "_coh_raw.tif";
                if (!rawCohStep.execute(fctx))
                    qWarning() << "[Ifg] CoherenceEstimator (raw) failed:" << fctx.errorMessage;
                GoldsteinFilterStep filtStep;
                if (!filtStep.execute(fctx)) {
                    qWarning() << "[Ifg] Goldstein failed:" << fctx.errorMessage;
                }
                CoherenceEstimator cohStep;
                if (!cohStep.execute(fctx))
                    qWarning() << "[Ifg] CoherenceEstimator failed:" << fctx.errorMessage;
            }
            if (mergedOk && mParams.enableFlatEarth) {
                double meanCoh = 0, validRatio = 0;
                if (coherenceStats(mergeBase + "_coh.tif", &meanCoh, &validRatio)) {
                    polQ["meanCoherence"] = meanCoh;   // 滤波后 (ASF 同口径)
                    polQ["validRatio"] = validRatio;
                    aggMeanCoh += meanCoh;
                    aggValidRatio += validRatio;
                    ++aggPolCount;
                }
                double rawMeanCoh = 0, rawValidRatio = 0;
                if (coherenceStats(mergeBase + "_coh_raw.tif", &rawMeanCoh, &rawValidRatio)) {
                    polQ["rawMeanCoherence"] = rawMeanCoh;   // 滤波前 (诊断口径)
                    polQ["rawValidRatio"] = rawValidRatio;
                    aggRawMeanCoh += rawMeanCoh;
                    ++aggRawPolCount;
                }
                polQualArr.append(polQ);
            }

            // Stage 3: HSV 彩色渲染
            bool visOk = false;
            if (mergedOk && mParams.enableVisualization) {
                PhaseVisualizer vis;
                visOk = vis.execute(fctx);
                if (visOk && !qsar.stages.contains("visualization"))
                    qsar.stages << "visualization";
            }

            // legacy 兼容输出: 从合并产品按列切片生成逐 IW flat/diff
            if (mergedOk && mParams.legacyPerIwOutputs) {
                QDir().mkpath(outputDir + "/legacy_iw");
                int cumCol = 0;
                for (int i = 0; i < metas.size(); ++i) {
                    const int wCols = geomTable.swaths[i].width;
                    const QString iwName = QStringLiteral("%1_%2")
                        .arg(metas[i].swath).arg(pol);
                    const QString dstBase = outputDir + "/legacy_iw/" + iwName;
                    if (!fctx.outputBand.flatFile.isEmpty()) {
                        sliceColumns(fctx.flatSourcePath,
                            dstBase + "_flat.tif", cumCol, wCols);
                        sliceColumns(fctx.outputBand.flatPhaseFile.isEmpty()
                            ? QString() : flatDir + "/S1_" + pol + "_flat_phase.tif",
                            dstBase + "_flat_phase.tif", cumCol, wCols);
                    }
                    if (!fctx.outputBand.diffFile.isEmpty()) {
                        sliceColumns(diffDir + "/S1_" + pol + "_diff.tif",
                            dstBase + "_diff.tif", cumCol, wCols);
                        sliceColumns(diffDir + "/S1_" + pol + "_diff_phase.tif",
                            dstBase + "_diff_phase.tif", cumCol, wCols);
                    }
                    cumCol += wCols;
                }
            }

            // ── 合并产品 QSAR 波段 (可见: phase_color + coh; 中间体隐藏) ──
            QsarBand qbM;
            qbM.subSwath = "IW"; qbM.polarization = pol;
            qbM.file = QStringLiteral("merge/S1_%1_phase.tif").arg(pol);
            qbM.phaseFile = qbM.file;
            qbM.ifgFile = QStringLiteral("merge/S1_%1_ifg.tif").arg(pol);
            qbM.cohFile = QStringLiteral("merge/S1_%1_coh.tif").arg(pol);
            qbM.flatFile = fctx.outputBand.flatFile;
            qbM.flatPhaseFile = fctx.outputBand.flatPhaseFile;
            qbM.diffFile = fctx.outputBand.diffFile;
            qbM.diffPhaseFile = fctx.outputBand.diffPhaseFile;
            qbM.layerType = "phase";
            qbM.defaultVisible = false;
            {
                GdalSlcReader dimRdr;
                if (dimRdr.open(mergeBase + "_ifg.tif")) {
                    qbM.width = dimRdr.width();
                    qbM.height = dimRdr.height();
                    dimRdr.close();
                }
            }
            qsar.bands.append(qbM);
            // 彩色渲染图层 (默认可见)
            if (visOk) {
                QsarBand qbColor;
                qbColor.subSwath = "IW"; qbColor.polarization = pol;
                qbColor.file = QStringLiteral("visualization/S1_%1_phase_color.tif").arg(pol);
                qbColor.layerType = "phase_color";
                qbColor.defaultVisible = true;
                qbColor.width = qbM.width;
                qbColor.height = qbM.height;
                qsar.bands.append(qbColor);
            }
            // 相干图层 (可见)
            QsarBand qbMCoh;
            qbMCoh.subSwath = "IW"; qbMCoh.polarization = pol;
            qbMCoh.file = QStringLiteral("merge/S1_%1_coh.tif").arg(pol);
            qbMCoh.cohFile = qbMCoh.file;
            qbMCoh.layerType = "coherence";
            qbMCoh.defaultVisible = true;
            qsar.bands.append(qbMCoh);
            // raw 相干图层 (滤波前诊断口径, 隐藏 — 配准健康直接读数)
            if (QFileInfo::exists(mergeBase + "_coh_raw.tif")) {
                QsarBand qbRawCoh;
                qbRawCoh.subSwath = "IW"; qbRawCoh.polarization = pol;
                qbRawCoh.file = QStringLiteral("merge/S1_%1_coh_raw.tif").arg(pol);
                qbRawCoh.cohFile = qbRawCoh.file;
                qbRawCoh.layerType = "coherence";
                qbRawCoh.defaultVisible = false;
                qsar.bands.append(qbRawCoh);
            }
            // flat/diff 中间体条目 (隐藏)
            if (!fctx.outputBand.flatPhaseFile.isEmpty()) {
                QsarBand qbF;
                qbF.subSwath = "IW"; qbF.polarization = pol;
                qbF.file = fctx.outputBand.flatPhaseFile;
                qbF.flatPhaseFile = qbF.file;
                qbF.flatFile = fctx.outputBand.flatFile;
                qbF.layerType = "flat_phase";
                qbF.defaultVisible = false;
                qsar.bands.append(qbF);
            }
            if (!fctx.outputBand.diffPhaseFile.isEmpty()) {
                QsarBand qbD;
                qbD.subSwath = "IW"; qbD.polarization = pol;
                qbD.file = fctx.outputBand.diffPhaseFile;
                qbD.diffPhaseFile = qbD.file;
                qbD.diffFile = fctx.outputBand.diffFile;
                qbD.layerType = "diff_phase";
                qbD.defaultVisible = false;
                qsar.bands.append(qbD);
            }
            // Goldstein 滤波后差分产品 (隐藏, 新口径 coh 估计的输入)
            if (!fctx.filteredIfgPath.isEmpty()
                && QFileInfo::exists(fctx.filteredIfgPath)) {
                QsarBand qbFlt;
                qbFlt.subSwath = "IW"; qbFlt.polarization = pol;
                qbFlt.file = fctx.filteredIfgPath.mid(outputDir.size() + 1);
                qbFlt.layerType = "diff_filt";
                qbFlt.defaultVisible = false;
                qsar.bands.append(qbFlt);
            }
            // 差分彩色图层 (隐藏)
            if (visOk && QFileInfo::exists(outputDir + "/visualization/S1_"
                                           + pol + "_diff_color.tif")) {
                QsarBand qbDC;
                qbDC.subSwath = "IW"; qbDC.polarization = pol;
                qbDC.file = QStringLiteral("visualization/S1_%1_diff_color.tif").arg(pol);
                qbDC.layerType = "diff_color";
                qbDC.defaultVisible = false;
                qsar.bands.append(qbDC);
            }
        }
    }

    // ═══ 质量聚合: 产品级摘要 + quality/quality.json 详细报告 ═══
    if (aggPolCount > 0) {
        meta.quality.meanCoherence = aggMeanCoh / aggPolCount;
        meta.quality.validRatio = aggValidRatio / aggPolCount;
        meta.quality.rawMeanCoherence = aggRawPolCount > 0
            ? aggRawMeanCoh / aggRawPolCount : 0.0;
        meta.quality.unwrapReady = meta.quality.meanCoherence >= 0.3
            && meta.quality.validRatio >= 0.5;
        meta.quality.detailFile = QStringLiteral("quality/quality.json");
        QDir().mkpath(outputDir + "/quality");
        qualityRoot["polarizations"] = polQualArr;
        qualityRoot["summary"] = QJsonObject{
            {QStringLiteral("meanCoherence"), meta.quality.meanCoherence},
            {QStringLiteral("rawMeanCoherence"), meta.quality.rawMeanCoherence},
            {QStringLiteral("validRatio"), meta.quality.validRatio},
            {QStringLiteral("unwrapReady"), meta.quality.unwrapReady}
        };
        try{stage::save(outputDir + "/quality/quality.json",qualityRoot);}
        catch(const std::exception& e){
            mRunning=false;emit errorOccurred(QString::fromUtf8(e.what()));emit finished(false,{});return;
        }
    }
    if(!succeeded||mCancelled){
        mRunning=false;emit finished(false,{});return;
    }
    QString qsarPath = outputDir + "/" + mParams.outputPrefix + ".qsar";
    if(!QsarIO::write(qsarPath,qsar)){
        mRunning=false;emit errorOccurred(QsarIO::lastError());emit finished(false,{});return;
    }

    emit progressChanged(100, QStringLiteral("干涉图生成完成 (%1/%2对)").arg(succeeded).arg(pairs.size()));
    legacy.setAutoRemove(false);emit finished(succeeded > 0, qsarPath);
    mRunning = false;
}
