#include "ui/mainwindow.h"
#include "products/Provenance.h"
#include "core/Utilities/Version.h"
#include "renderers/ProductPresentation.h"
#include "ui/Metadata/LosLegend.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QTreeWidget>

namespace
{
// Historical S1 results may have only a raster and a sibling report.
QString legacyReport(const QFileInfo& file, QString& type)
{
    if (!file.fileName().startsWith("S1_") && file.fileName() != "external_los_disp_mm.tif")
        return {};
    auto folder = file.dir();
    const struct {
        const char* type;
        const char* file;
    } reports[] = {{"LOSDisplacement", "displacement_quality.json"},
                   {"FilteredPhase", "filtered_quality.json"},
                   {"GeocodedPhase", "geocoded_quality.json"},
                   {"UnwrappedPhase", "unwrap_quality.json"},
                   {"Interferogram", "ifg_geometry.json"}};
    for (const auto& candidate : reports) {
        if (folder.exists(candidate.file)) {
            type = candidate.type;
            return folder.filePath(candidate.file);
        }
    }
    if (!folder.cdUp() || !folder.exists("ifg_geometry.json"))
        return {};
    type = "Interferogram";
    return folder.filePath("ifg_geometry.json");
}
} // namespace

bool MainWindow::showPhaseReport(const QString& path, const bandStyle::Presentation& display)
{
    const QFileInfo file(path);
    auto type = display.product.type;
    auto reportPath = display.product.report;
    auto doc = display.report;
    if (reportPath.isEmpty()) {
        QString legacyType;
        reportPath = legacyReport(file, legacyType);
        if (reportPath.isEmpty() || (!type.isEmpty() && type != legacyType))
            return false;
        type = legacyType;
        doc = bandStyle::readReport(reportPath, reportPath).data;
    }
    if (doc.isEmpty())
        return false;
    const bool displacement = type == "LOSDisplacement";
    const bool filtered = type == "FilteredPhase", geo = type == "GeocodedPhase";
    const bool unwrap = type == "UnwrappedPhase";
    if (!displacement && !filtered && !geo && !unwrap && type != "Interferogram")
        return false;
    const QDir folder = QFileInfo(reportPath).dir();
    const auto pol = doc["externalLos"].toBool()           ? QStringLiteral("未声明")
                     : display.band.polarization.isEmpty() ? file.fileName().section('_', 1, 1)
                                                           : display.band.polarization;
    if (type == "Interferogram") {
        QJsonObject selected;
        for (auto item : doc["products"].toArray())
            if (item.toObject()["polarization"].toString() == pol)
                selected = item.toObject();
        for (QString key : QStringList{"processingHistory", "created", "source", "version"})
            if (doc.contains(key))
                selected[key] = doc.value(key);
        doc = selected;
    }
    if (doc.isEmpty())
        return false;
    mPhaseInfo->clear();
    QTreeWidgetItem* group = nullptr;
    auto section = [&](QString title, bool expanded = true) {
        group = new QTreeWidgetItem(mPhaseInfo, QStringList{title});
        group->setFirstColumnSpanned(true);
        group->setExpanded(expanded);
        group->setBackground(0, QColor("#dbeaf4"));
    };
    section(tr("产品信息"));
    auto add = [&](QString k, QJsonValue v) {
        if (v.isUndefined() || v.isNull())
            return;
        auto value = v.isDouble() ? QString::number(v.toDouble(), 'g', 8) : v.toString();
        if (value.isEmpty())
            value = QStringLiteral("未记录");
        auto row = new QTreeWidgetItem(group, {k, value});
        row->setToolTip(0, k);
        row->setToolTip(1, value);
    };
    add("产品", displacement ? "LOS 相对位移"
                : filtered   ? "雷达滤波"
                : geo        ? "地理编码"
                : unwrap     ? "解缠相位"
                             : "干涉图");
    add("极化", pol);
    add("产品生成版本", doc["version"]);
    add("软件版本", INSAR_VERSION);
    add("文件", file.fileName());
    const auto gridInfo = doc["outputGrid"].toObject();
    if (!gridInfo.isEmpty()) {
        section(tr("地图目标格网"));
        add("格网来源", gridInfo["policy"]);
        add("参考文件", gridInfo["reference"]);
        add("跨 UTM 分带", gridInfo["crossesZones"].toBool() ? tr("是") : tr("否"));
        add("列数", gridInfo["width"]);
        add("行数", gridInfo["height"]);
        add("像元约定", gridInfo["pixelRegistration"]);
        add("中央经线 (°)", gridInfo["centralMeridianDeg"]);
        add("最大抽样尺度偏差", gridInfo["maxSampledScaleError"]);
        add("已复核地图文件", doc["verifiedGridCount"]);
        add("水平坐标系", gridInfo["wkt"]);
        const auto heightInfo = doc["demPreflight"].toObject();
        add("DEM 抽检", heightInfo["status"]);
        add("抽检有效数", heightInfo["usable"]);
        add("抽检总数", heightInfo["samples"]);
        add("高程换算", heightInfo["conversion"]);
    }
    auto keyLegend = display.legend;
    if (!keyLegend.isEmpty()) {
        section(tr("类别图例"));
        for (auto t : keyLegend.split("  ", Qt::SkipEmptyParts)) {
            add(t.left(1), t.mid(1));
            if (display.style != bandStyle::Style::Components &&
                keyLegend != bandStyle::legend("_components")) {
                auto row = group->child(group->childCount() - 1);
                row->setBackground(0, bandStyle::color(t.left(1).toInt()));
                row->setForeground(0, Qt::white);
            }
        }
    }
    section(tr("来源和处理历史"), false);
    add("来源", doc["source"]);
    add("生成时间 UTC", doc["created"]);
    for (auto step : doc["processingHistory"].toArray()) {
        auto s = step.toObject();
        add("处理历史", s["stage"].toString() + " · " + s["version"].toString() + " · " +
                            s["directory"].toString() + " · " + s["created"].toString());
    }
    if (doc["processingHistory"].toArray().size() < 2) {
        for (const auto& p : provenance::trace(folder, doc))
            add("来源回溯", p);
    }
    section(tr("处理参数与质量"));
    auto scope = doc["commonScope"].toObject();
    add("统一阈值", scope["threshold"]);
    add("统一合格像元", scope["pixels"]);
    add("统一残差点", scope["residues"]);
    if (displacement) {
        section(doc["externalLos"].toBool() ? tr("外部 LOS 位移 · 毫米 · 正值朝向卫星")
                                            : tr("视线向位移 · 早至晚"));
        if (doc["externalLos"].toBool()) {
            add("原始单位", doc["inputUnit"]);
            add("原始正方向", doc["inputPositive"]);
            add("质量依据", QStringLiteral("仅有效像元，无质量等级及参考点"));
        }
        auto obs = doc["observation"].toObject();
        add("主影像", obs["masterTime"]);
        add("辅影像", obs["slaveTime"]);
        add("波长 (m)", obs["wavelengthM"]);
        add("mm/rad", doc["mmPerRad"]);
        add("参考方法", doc["referenceMethod"]);
        const auto cycles76 = doc["cycleCandidates"].toObject();
        if (!cycles76.isEmpty()) {
            add("整周长度 (mm)", cycles76["periodMm"]);
            add("相邻跳变候选", cycles76["edgePixels"]);
            if (cycles76["asfAvailable"].toBool())
                add("ASF 近整周候选", cycles76["asfPixels"]);
        }
        const auto height76 = doc["heightDiagnostic"].toObject();
        if (!height76.isEmpty()) {
            add("高程诊断", height76["status"]);
            add("去平面偏相关", height76["partialCorrelation"]);
            add("高程项 (mm/km)", height76["mmPerKmHeight"]);
        }
        add("参考相位 (rad)", doc["referenceRad"]);
        add("参考像元", doc["referencePixels"]);
        add("最低等级", doc["minimumGrade"]);
        add("连通域", doc["component"]);
        add("有效像元", doc["validPixels"]);
        add("覆盖率 (%)", doc["gridCoveragePercent"]);
        double L = doc["limitMm"].toDouble();
        losLegend->limit = L;
        losLegend->update();
        showReferenceFrames(path, doc);
        add("参考区有效率 (%)", doc["referenceValidPercent"]);
        add("参考标准差 (mm)", doc["referenceStdMm"]);
        add("参考 MAD (mm)", doc["referenceMadMm"]);
        auto trend = [&](QString title, QJsonObject f) {
            if (f.isEmpty())
                return;
            section(title);
            add("东向 (mm/km)", f["eastMmKm"]);
            add("北向 (mm/km)", f["northMmKm"]);
            add("平面 R²", f["rSquared"]);
            add("残差 RMS (mm)", f["residualRmsMm"]);
        };
        add("蓝 · 远离 (mm)", -L);
        add("白 · 参考 (mm)", 0.0);
        add("红 · 接近 (mm)", L);
        trend("全图平面趋势", doc["plane"].toObject());
        auto cmp = doc["localMinusASF"].toObject();
        if (!cmp.isEmpty()) {
            trend("共同区 · 本地", cmp["localPlane"].toObject());
            trend("共同区 · ASF", cmp["asfPlane"].toObject());
            trend("共同区 · 差值", cmp["differencePlane"].toObject());
            section(tr("本地 − ASF"));
            add("共同像元", cmp["pixels"]);
            add("ASF mm/rad", cmp["asfSlopeMmPerRad"]);
            add("偏差 (mm)", cmp["meanMm"]);
            add("RMSE (mm)", cmp["rmsMm"]);
            add("P95 绝对差 (mm)", cmp["p95AbsMm"]);
        }
    } else if (filtered || geo) {
        auto qa = doc["filterQuality"].toObject();
        add("共同有效像元", qa["commonPixels"]);
        add("滤波前残差点", qa["residuesBefore"]);
        add("滤波后残差点", qa["residuesAfter"]);
        add("残差减少 (%)", qa["residueReductionPercent"]);
        add("相位变化 RMS (rad)", qa["wrappedChangeRmseRad"]);
        auto cmp = doc["comparison"].toObject();
        add("插值比例 (%)", cmp["interpolatedPercent"]);
        add("回退像元", cmp["fallbackPixels"]);
        add("相对最近邻 RMSE (rad)", cmp["rmseRad"]);
        add("差值超过 π", cmp["overPi"]);
        add("P99 |差值| (rad)", cmp["p99Rad"]);
        add("异常簇数", cmp["clusterCount"]);
        add("最大簇像元", cmp["largestCluster"]);
        section(tr("网格与算法"));
        auto label = [](QJsonValue v) -> QJsonValue {
            if (v == "nearest")
                return QStringLiteral("最近邻");
            if (v == "component bilinear + nearest fallback")
                return QStringLiteral("连通域双线性，失败回退最近邻");
            if (v == "RangeDoppler")
                return QStringLiteral("距离多普勒");
            if (v == "parentRadarLookup")
                return QStringLiteral("父产品雷达定位表");
            return v;
        };
        add("宽度", doc["width"]);
        add("高度", doc["height"]);
        add("滤波", doc["filter"]);
        add("α", doc["filterAlpha"]);
        add("FFT", doc["filterWindow"]);
        add("相位重采样", label(doc["method"]));
        add("几何模型", label(doc["geocodingModel"]));
        add("质量波段重采样", label(doc["qualityMethod"]));
        add("定位方式", label(doc["geolocationMode"]));
        add("目标 EPSG", doc["targetEPSG"]);
        add("有效像元", doc["validPixels"]);
        add("插值像元", doc["interpolatedPixels"]);
        add("坐标系", doc["crs"]);
        add("定位索引", doc["radarLookup"]);
    } else if (unwrap) {
        add("水体", doc["waterPixels"]);
        add("未知", doc["unknownPixels"]);
        add("掩膜", doc["validityMode"]);
        add("水域估计视数（诊断）", doc["looksEstimate"]);
        add("耗时 (ms)", doc["elapsedMs"]);
        add("正残差点", doc["positiveResidues"]);
        add("负残差点", doc["negativeResidues"]);
        add("改进次数", doc["network"].toObject()["completedImprovements"]);
        if (doc.contains("algorithm")) {
            add("算法", doc["algorithm"]);
            add("初始化", doc["init"]);
            add("代价模型", doc["costModel"]);
            add("假设独立视数", doc["looksAssumed"]);
            add("滤波", doc["filter"]);
            if (doc.contains("snaphuCoverage"))
                add("可靠覆盖率 (%)", 100 * doc["snaphuCoverage"].toDouble());
            add("排除像元", doc["excludedPixels"]);
            if (doc.contains("tileCount")) {
                add("解缠分块数", doc["tileCount"]);
                add("单侧重叠（像元）", doc["halo"]);
                add("弱匹配", doc["weakPairs"]);
                add("整周冲突", doc["cycleConflicts"]);
                add("跨缝大于 π 候选", doc["seamDiagnostics"].toObject()["overPiCandidates"]);
                add("跳过区像元", doc["unprocessedPixels"]);
            }
            add("终止代价", doc["network"].toObject()["finalCost"]);
        }
        add("坐标", doc["mapGrid"].toBool() ? "地图" : "雷达");
        add("相干性阈值", doc["coherenceMin"]);
        add("集中度阈值", doc["concentrationMin"]);
        add("合格像元", doc["eligible"]);
        add("保留像元", doc["kept"]);
        add("独立域总像元", doc["localKept"]);
        add("全部连通域", doc["regions"]);
        if (doc.contains("independentRegions"))
            add("保留域数", doc["independentRegions"].toArray().size());
        add("重缠 RMSE (rad)", doc["rewrapRmseRad"]);
        add("主域候选边", doc["cycleCandidateEdges"]);
        if (doc.contains("cycleClusters"))
            add("全部候选簇", doc["cycleClusters"].toArray().size());
        if (doc.contains("localOutput"))
            add("局部相位说明", "每域独立零点，禁止直接跨域比较");
    } else {
        add("滤波", doc["filter"]);
        add("α", doc["filterAlpha"]);
        add("FFT", doc["filterWindow"]);
        if (doc["epsg"].toInt() > 0)
            add("EPSG", doc["epsg"]);
        add("距离向多视", doc["rangeLooks"]);
        add("方位向多视", doc["azimuthLooks"]);
        add("垂直基线 (m)", doc["perpendicularM"]);
        add("相位参考", doc["phaseReference"]);
        add("地图相干性均值", doc["meanMapCoherence"]);
        add("相位集中度均值", doc["meanMapCorr"]);
        auto audit = doc["referenceChecks"].toObject();
        add("加密单元", audit["refinedCells"]);
        add("加密前 RMS (rad)", audit["adaptiveBefore"].toObject()["rmseRad"]);
        add("加密后 RMS (rad)", audit["adaptiveAfter"].toObject()["rmseRad"]);
        add("加密后最大值 (rad)", audit["adaptiveAfter"].toObject()["maxAbsRad"]);
    }
    section(tr("文件路径"), false);
    add("数据", file.absoluteFilePath());
    add("质量报告", reportPath);
    return true;
}
