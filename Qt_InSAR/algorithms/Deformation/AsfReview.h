#pragma once
#include "algorithms/Deformation/AsfDiagnostics.h"
namespace losprobe {
namespace asf {
inline void restore(Result &r, QString path) {
    r.path = path;
    QDir dir(path);
    auto q = stage::read(dir.filePath("asfdiagnostic_quality.json"));
    r.report = q;
    r.w = q["width"].toInt();
    r.h = q["height"].toInt();
    r.cfg.threshold = q["thresholdMm"].toDouble();
    r.period = q["periodMm"].toDouble();
    r.area = q["pixelAreaKm2"].toDouble();
    File d(static_cast<GDALDataset *>(GDALOpen(dir.filePath("difference_mm.tif").toUtf8(), GA_ReadOnly)));
    ensure(d && r.w > 0 && r.h > 0 && qint64(r.w) * r.h <= INT_MAX && r.cfg.threshold > 0 &&
               d->GetGeoTransform(r.gt) == CE_None,
           "诊断报告或栅格无效");
    r.wkt = d->GetProjectionRef();
    auto get = [&](QString f) { return aligned(dir.filePath(f + ".tif"), r); };
    r.delta = get("difference_mm");
    r.local = get("pairedLocal_mm");
    r.external = get("pairedASF_mm");
    auto ids = get("patchId");
    auto features = stage::read(dir.filePath("centers.geojson"))["features"].toArray();
    ensure(features.size() == q["patches"].toInt(-1), "缺少斑块或数量不符");
    QVector<int> index(features.size() + 1, -1), counts(index.size());
    auto keys = fields();
    for (auto f : features) {
        auto props = f.toObject()["properties"].toObject();
        auto n = [&](int i) { return props[keys[i]].toDouble(NAN); };
        Patch p;
        p.id = props["ID"].toInt();
        ensure(p.id > 0 && p.id < index.size() && index[p.id] < 0, "斑块编号错误");
        index[p.id] = r.patches.size();
        p.count = props[keys[1]].toInt();
        p.lon = n(3);
        p.lat = n(4);
        p.mean = n(5);
        p.median = n(6);
        p.peak = n(7);
        p.cycle = props[keys[8]].toInt();
        p.support = n(9) / 100;
        p.residual = n(10);
        p.edge = props[keys[11]].toInt();
        p.height = n(12);
        p.coherence = n(13);
        for (int i = 1; i <= 5; i++)
            p.grades[i] = props[keys[13 + i]].toInt();
        int y = props[keys[19]].toInt(-1), x = props[keys[20]].toInt(-1);
        ensure(x >= 0 && x < r.w && y >= 0 && y < r.h && ids[y * r.w + x] == p.id, "峰值位置与栅格不符");
        p.peakPixel = y * r.w + x;
        r.patches << p;
    }
    r.labels.resize(ids.size());
    int valid = 0;
    for (int i = 0; i < ids.size(); i++) {
        if (std::isfinite(r.delta[i])) {
            ++valid;
            ensure(std::isfinite(r.local[i]) && std::isfinite(r.external[i]), "配对像元无效");
        }
        if (!std::isfinite(ids[i]) || ids[i] == 0)
            continue;
        ensure(ids[i] >= 1 && ids[i] < index.size() && ids[i] == std::floor(ids[i]), "无效斑块");
        int id = r.labels[i] = int(ids[i]);
        ++counts[id];
        r.patches[index[id]].rect |= QRect(i % r.w, i / r.w, 1, 1);
    }
    for (auto &p : r.patches)
        ensure(p.count == counts[p.id], "斑块像元数不符");
    ensure(valid == q["paired"].toInt(), "配对数量不符");
    distribution(r);
}
} // namespace asf
} // namespace losprobe
