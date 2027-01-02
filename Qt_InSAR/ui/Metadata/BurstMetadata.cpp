#include "ui/mainwindow.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QTreeWidget>
#include "io/SAFE/BurstMetadataReader.h"
#include "products/Stage.h"

bool MainWindow::showBurstMetadata(const QFileInfo& file, bool hadFrames)
{
    auto dir = file.dir();
    auto stem = file.completeBaseName().section('_', 0, -2);
    auto report = stage::read(dir.filePath("burst_quality.json"));
    auto rows = report["bursts"].toArray();
    bool joint = file.suffix() == "vrt";
    mPhaseInfo->clear();
    auto section = [&](QString label) {
        auto node = new QTreeWidgetItem(mPhaseInfo, QStringList{label});
        node->setFirstColumnSpanned(true);
        node->setExpanded(true);
        node->setBackground(0, QColor("#dbeaf4"));
        return node;
    };
    auto g = section("Burst · 雷达坐标");
    auto add = [&](QString k, QJsonValue v) {
        if (v.isUndefined() || v.isNull())
            return;
        auto value = v.toVariant().toString();
        auto row = new QTreeWidgetItem(g, QStringList{k, value});
        row->setToolTip(0, k);
        row->setToolTip(1, value);
    };
    add("来源", report["sourceKind"]);
    add("子条带", report["swath"]);
    add("极化", report["polarization"]);
    add("当前文件", file.fileName());
    add("产品 Burst 数", rows.size());
    add("地图定位", "Alt + 左键选择覆盖区");
    if (joint)
        add("组织方式", stem == "subset" ? "连续子集 · 保留重叠" : "联合预览 · 不保证连续");
    auto pairs = report["stack"].toObject()["overlaps"].toArray();
    if (pairs.isEmpty() && rows.size() > 1)
        pairs = burstOverlap::pairs(dir, rows);
    for (auto pair : pairs) {
        auto a = pair.toObject();
        g = section(QString("重叠诊断 · B%1 / B%2").arg(a["previous"].toInt()).arg(a["current"].toInt()));
        add("时间重叠 (行)", a["theoreticalRows"]);
        if (a["available"].toBool()) {
            add("有效交集 (行)", a["validRows"]);
            add("匹配像元对", a["validPixels"]);
            add("有效占比 (%)", QString::number(a["validPercent"].toDouble(), 'f', 3));
        } else
            add("交集", "无可比较行或缺少注释");
    }
    for (auto item : rows) {
        auto o = item.toObject();
        auto base = o["name"].toString();
        if (!joint && stem != base)
            continue;
        if (base != QFileInfo(base).fileName())
            continue;
        auto meta = stage::read(dir.filePath(base + ".json"));
        auto t = meta["burst"].toObject(), sensor = meta["sensor"].toObject();
        g = section(base);
        g->setExpanded(!joint || item == rows.first());
        add("卫星", sensor["missionId"]);
        add("轨道方向", sensor["orbitDirection"]);
        add("波长 (m)", sensor["wavelength"]);
        add("距离采样 (m)", sensor["rangeSpacing"]);
        add("方位采样 (m)", sensor["azimuthSpacing"]);
        add("绝对编号", t["absoluteId"]);
        add("开始 UTC", t["azimuthTime"]);
        add("附加微秒", o["azimuthSubMsUs"]);
        add("方位间隔 (s)", o["azimuthTimeInterval"]);
        add("源起始行 (0 基)", o["firstLine0"]);
        add("联合起始行 (0 基)", o["stackFirstLine0"]);
        add("列数", o["samples"]);
        add("行数", o["lines"]);
        add("前段重叠估计 (行)", o["overlapPreviousRowsEstimate"]);
        add("有效像元", o["validPixels"]);
        add("掩膜来源", o["maskSource"]);
        add("复数回读像元", o["verifiedComplexPixels"]);
        add("跨来源一致像元", o["crossCheckedPixels"]);
    }
    return showBurstFrames(dir, stem, hadFrames);
}
