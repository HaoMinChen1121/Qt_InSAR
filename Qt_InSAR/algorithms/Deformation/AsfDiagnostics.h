#include "products/ProductDirectory.h"
#pragma once
#include "domain/spatial/CoordinateService.h"
#include "algorithms/Deformation/LosProbe.h"
#include "domain/spatial/PixelGrid.h"
#include "algorithms/Deformation/Los76.h"
#include <QDebug>
#include <QPointF>
#include <QRect>
#include <QRegularExpression>
#include <atomic>
namespace losprobe {
namespace asf {
using Grid = QVector<float>;
using File = std::unique_ptr<GDALDataset, Close>;
struct Config {
    QString dir, input, out, dem, coh;
    double threshold = 2, tolerance = 1;
    int minimum = 3;
};
struct Patch {
    int id = 0, count = 0, cycle = 0, peakPixel = 0, edge = INT_MAX;
    double lon = 0, lat = 0, mean = 0, median = 0, peak = 0, support = 0, residual = 0, height = NAN,
           coherence = NAN;
    int grades[6] = {};
    QRect rect;
};
struct Result {
    int w = 0, h = 0;
    double gt[6] = {}, area = 0, period = 0;
    QString wkt, path, error;
    Config cfg;
    Grid local, external, delta;
    QVector<int> labels;
    QVector<Patch> patches;
    QJsonObject report;
};
inline double quant(Grid &v, double q = .5) {
    ensure(!v.isEmpty(), "无有效样本");
    std::sort(v.begin(), v.end());
    double j = q * (v.size() - 1);
    int i = int(j);
    return v[i] + (j - i) * (double(v[qMin(i + 1, v.size() - 1)]) - v[i]);
}
inline Grid read(GDALDataset *d) {
    int w = d->GetRasterXSize(), h = d->GetRasterYSize();
    Grid v(w * h);
    auto b = d->GetRasterBand(1);
    ensure(b->RasterIO(GF_Read, 0, 0, w, h, v.data(), w, h, GDT_Float32, 0, 0) == CE_None, "栅格读取失败");
    int has = 0;
    float nd = float(b->GetNoDataValue(&has));
    if (has)
        for (float &x : v)
            if (x == nd)
                x = NAN;
    return v;
}
inline void validateBand(GDALDataset *d, bool los) {
    auto b = d->GetRasterBand(1);
    ensure(!GDALDataTypeIsComplex(b->GetRasterDataType()) && b->GetScale() == 1 && b->GetOffset() == 0,
           "仅支持未缩放的实数栅格");
    if (los) {
        ensure(!(b->GetMaskFlags() & GMF_ALPHA), "ASF 含外部透明掩膜，需先整理 NoData");
        auto u = QString::fromUtf8(b->GetUnitType()).trimmed().toLower();
        ensure(QStringList{"", "m", "meter", "meters", "metre", "metres"}.contains(u) &&
                   (b->GetRasterDataType() == GDT_Float32 || b->GetRasterDataType() == GDT_Float64),
               "ASF LOS 需要浮点米单位");
    }
}
inline Grid aligned(QString path, const Result &r, bool los = false) {
    File d(static_cast<GDALDataset *>(GDALOpen(path.toUtf8(), GA_ReadOnly)));
    OGRSpatialReference crs;
    double gt[6];
    ensure(d && d->GetRasterCount() == 1 && d->GetRasterXSize() == r.w && d->GetRasterYSize() == r.h &&
               d->GetGeoTransform(gt) == CE_None && crs.SetFromUserInput(r.wkt.toUtf8()) == OGRERR_NONE &&
               d->GetSpatialRef() && crs.IsSame(d->GetSpatialRef()),
           "栅格尺寸或坐标系不一致 " + path);
    for (int i = 0; i < 6; i++)
        ensure(std::abs(gt[i] - r.gt[i]) < 1e-7, "栅格原点或分辨率不一致");
    validateBand(d.get(), los);
    auto b = d->GetRasterBand(1);
    auto a = read(d.get());
    if (!(b->GetMaskFlags() & (GMF_ALL_VALID | GMF_NODATA))) {
        QVector<uchar> mask(a.size());
        ensure(b->GetMaskBand()->RasterIO(GF_Read, 0, 0, r.w, r.h, mask.data(), r.w, r.h, GDT_Byte, 0, 0) ==
                   CE_None,
               "掩膜读取失败");
        for (int i = 0; i < a.size(); i++)
            if (!mask[i])
                a[i] = NAN;
    }
    return a;
}
inline void validate(QString file, QJsonObject q) {
    auto obs = q["observation"].toObject();
    auto m = QDateTime::fromString(obs["masterTime"].toString(), Qt::ISODate).toUTC(),
         s = QDateTime::fromString(obs["slaveTime"].toString(), Qt::ISODate).toUTC();
    if (s < m)
        std::swap(m, s);
    QString pair = m.toString("yyyyMMdd'T'hhmmss") + "_" + s.toString("yyyyMMdd'T'hhmmss") + "_" +
                   q["polarization"].toString();
    QString name = QFileInfo(file).fileName();
    ensure(m.isValid() && s.isValid() && m < s && q["timeOrder"] == "earlier_to_later" &&
               q["positive"] == "toward_satellite" && q["unit"] == "mm" &&
               q["polarization"].toString().size() == 2 && name.contains("_" + pair, Qt::CaseInsensitive) &&
               name.endsWith("_los_disp.tif", Qt::CaseInsensitive),
           "请使用同一时间对、同极化、早至晚的 ASF 原名 *_los_disp.tif");
}
inline QStringList fields() {
    return {"ID",         "像元",          "面积 km²", "经度",     "纬度",        "均差 mm",
            "中位 mm",    "最大绝对差 mm", "候选周数", "支持率 %", "中位残差 mm", "到无效边界 像元",
            "平均高程 m", "平均相干性",    "等级1",    "等级2",    "等级3",       "等级4",
            "等级5",      "峰值行0",       "峰值列0"};
}
inline QStringList row(const Result &r, const Patch &p) {
    QStringList a;
    for (double x : QVector<double>{double(p.id), double(p.count), p.count * r.area, p.lon, p.lat, p.mean,
                                    p.median, p.peak, double(p.cycle), 100 * p.support, p.residual,
                                    double(p.edge), p.height, p.coherence})
        a << num(x);
    for (int i = 1; i <= 5; i++)
        a << num(p.grades[i]);
    return a << num(p.peakPixel / r.w) << num(p.peakPixel % r.w);
}
inline void writeFile(QString path, QByteArray bytes) {
    QSaveFile f(path);
    ensure(f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit(), "输出失败 " + path);
}
inline void analyze(Result &r, const Grid &grade, const Grid &dem, const Grid &coh,
                    const std::atomic_bool &cancel) {
    const int w = r.w, h = r.h, n = w * h;
    auto &d = r.delta;
    auto c = r.cfg;
    ensure(c.threshold > 0 && c.minimum >= 1 && c.tolerance > 0 && c.tolerance < r.period / 2,
           "检查阈值和波长");
    QVector<int> dist(n, 0);
    r.labels.fill(0, n);
    double sum = 0, absSum = 0, sq = 0;
    Grid absVals;
    int anomalies = 0;
    struct Stat {
        int n = 0;
        double sum = 0, sq = 0;
    };
    QMap<QString, Stat> strata;
    auto add = [&](QString key, double v) {
        auto &g = strata[key];
        g.n++;
        g.sum += v;
        g.sq += v * v;
    };
    for (int i = 0; i < n; i++) {
        if (i % w == 0)
            ensure(!cancel, "已取消");
        if (!std::isfinite(d[i]))
            continue;
        int x = i % w, y = i / w;
        dist[i] = 1 + qMin(x ? dist[i - 1] : 0, y ? dist[i - w] : 0);
        double v = d[i];
        sum += v;
        absSum += std::abs(v);
        sq += v * v;
        absVals << float(std::abs(v));
        if (std::abs(v) > c.threshold) {
            r.labels[i] = -1;
            anomalies++;
        }
        add("grade_" + num(grade[i]), v);
        if (!dem.isEmpty() && std::isfinite(dem[i]))
            add("height_lower_m_" + num(500 * std::floor(dem[i] / 500.)), v);
        if (!coh.isEmpty() && std::isfinite(coh[i]))
            add("coherence_lower_" + num(qMin(9, int(coh[i] * 10)) / 10.), v);
    }
    int count = absVals.size();
    ensure(count > 0, "共同有效区为空");
    r.report["paired"] = count;
    r.report["pixelAreaKm2"] = r.area;
    r.report["biasMm"] = sum / count;
    r.report["maeMm"] = absSum / count;
    r.report["rmseMm"] = std::sqrt(sq / count);
    r.report["p95AbsMm"] = quant(absVals, .95);
    r.report["maxAbsMm"] = absVals.last();
    Grid().swap(absVals);
    r.report["anomalies"] = anomalies;
    r.report["areaKm2"] = anomalies * r.area;
    QJsonObject groups;
    for (auto it = strata.begin(); it != strata.end(); ++it) {
        auto g = it.value();
        groups[it.key()] =
            QJsonObject{{"pixels", g.n}, {"biasMm", g.sum / g.n}, {"rmseMm", std::sqrt(g.sq / g.n)}};
    }
    r.report["groups"] = groups;
    for (int i = n - 1; i >= 0; --i)
        if (dist[i])
            dist[i] = qMin(dist[i], 1 + qMin(i % w == w - 1 ? 0 : dist[i + 1], i >= n - w ? 0 : dist[i + w]));
    OGRSpatialReference src, dst;
    ensure(src.importFromWkt(r.wkt.toUtf8().constData())==OGRERR_NONE && dst.importFromEPSG(4326)==OGRERR_NONE,"空间参考解析失败");
    spatial::CoordinateService tr(src,dst);
    ensure(tr.ready(),tr.error());
    int candidates = 0;
    for (int start = 0; start < n; start++)
        if (r.labels[start] == -1) {
            ensure(!cancel, "已取消");
            Patch p;
            p.id = r.patches.size() + 1;
            QVector<int> queue{start};
            r.labels[start] = p.id;
            Grid samples;
            double sx = 0, sy = 0, dh = 0, cc = 0;
            int nh = 0, nc = 0;
            for (int j = 0; j < queue.size(); j++) {
                int i = queue[j], x = i % w, y = i / w;
                if (j % 65536 == 0)
                    ensure(!cancel, "已取消");
                samples << d[i];
                p.mean += d[i];
                sx += x + .5;
                sy += y + .5;
                p.rect |= QRect(x, y, 1, 1);
                p.edge = qMin(p.edge, dist[i]);
                if (std::abs(d[i]) > p.peak) {
                    p.peak = std::abs(d[i]);
                    p.peakPixel = i;
                }
                if (grade[i] >= 1 && grade[i] <= 5)
                    p.grades[int(grade[i])]++;
                if (!dem.isEmpty() && std::isfinite(dem[i])) {
                    dh += dem[i];
                    nh++;
                }
                if (!coh.isEmpty() && std::isfinite(coh[i])) {
                    cc += coh[i];
                    nc++;
                }
                for (int b = qMax(0, y - 1); b <= qMin(y + 1, h - 1); b++)
                    for (int a = qMax(0, x - 1); a <= qMin(x + 1, w - 1); a++) {
                        int t = b * w + a;
                        if (r.labels[t] == -1 && std::signbit(d[t]) == std::signbit(d[i])) {
                            r.labels[t] = p.id;
                            queue << t;
                        }
                    }
            }
            p.count = queue.size();
            p.mean /= p.count;
            p.median = quant(samples);
            if (nh)
                p.height = dh / nh;
            if (nc)
                p.coherence = cc / nc;
            double k = std::round(p.median / r.period);
            p.residual = p.median - k * r.period;
            int votes = 0;
            for (double v : samples)
                if (k && std::abs(v - k * r.period) <= c.tolerance)
                    votes++;
            p.support = double(votes) / p.count;
            if (p.count >= c.minimum && p.support >= .8 && std::abs(k) < INT_MAX) {
                p.cycle = int(k);
                candidates++;
            }
            GDALApplyGeoTransform(r.gt, sx / p.count, sy / p.count, &p.lon, &p.lat);
            auto center=tr.convert({p.lon,p.lat});
            ensure(center.ok(),QStringLiteral("中心坐标转换失败 ")+center.detail);
            p.lon=center.point.x;p.lat=center.point.y;
            r.patches << p;
        }
    std::sort(r.patches.begin(), r.patches.end(),
              [](const Patch &a, const Patch &b) { return a.peak > b.peak; });
    r.report["patches"] = r.patches.size();
    r.report["candidates"] = candidates;
}
inline int level(double v) {
    double a = std::abs(v);
    return a <= .5 ? 1 : a <= 1 ? 2 : a <= 2 ? 3 : a <= 5 ? 4 : a <= 10 ? 5 : a <= 20 ? 6 : 7;
}
inline void distribution(Result &r) {
    QVector<int> bins(102), levels(7);
    for (float x : r.delta)
        if (std::isfinite(x)) {
            ++levels[level(x) - 1];
            ++bins[x < -5 ? 0 : x >= 5 ? 101 : 1 + int((double(x) + 5) * 10)];
        }
    QJsonArray a, b;
    for (int n : bins)
        a.append(n);
    for (int n : levels)
        b.append(n);
    r.report["histogram"] = a;
    r.report["levels"] = b;
    auto groups = r.report["groups"].toObject();
    int excess[6] = {};
    for (const auto &p : r.patches)
        for (int i = 1; i <= 5; ++i)
            excess[i] += p.grades[i];
    for (int i = 1; i <= 5; ++i) {
        QString key = "grade_" + num(i);
        auto g = groups[key].toObject();
        int n = g["pixels"].toInt();
        if (!n)
            continue;
        g["excess"] = excess[i];
        g["ratePct"] = 100. * excess[i] / n;
        groups[key] = g;
    }
    r.report["groups"] = groups;
    Grid signedValues;
    signedValues.reserve(r.report["paired"].toInt());
    for (float v : r.delta)
        if (std::isfinite(v))
            signedValues << v;
    ensure(!signedValues.isEmpty(), "无有效配对");
    std::sort(signedValues.begin(), signedValues.end());
    int n = signedValues.size();
    for (int pct : {5, 50, 95}) {
        double idx = (n - 1) * (pct / 100.);
        int l = int(idx);
        r.report["signedP" + num(pct)] =
            signedValues[l] + (idx - l) * (signedValues[qMin(n - 1, l + 1)] - signedValues[l]);
    }
    QJsonArray signedCdf, absCdf;
    for (int i = -100; i <= 100; ++i) {
        float x = float(i / 20.);
        auto end = std::upper_bound(signedValues.cbegin(), signedValues.cend(), x);
        signedCdf.append(int(end - signedValues.cbegin()));
        if (i >= 0)
            absCdf.append(int(end - std::lower_bound(signedValues.cbegin(), signedValues.cend(), -x)));
    }
    r.report["signedCdf"] = signedCdf;
    r.report["absCdf"] = absCdf;
}

inline void run(Result &r, const std::atomic_bool &cancel) {
    auto c = r.cfg;
    QDir dir(c.dir);
    Product p(dir, true);
    ensure(!p.imported,"独立位移缺少参考点和质量波段，不能执行 ASF 差异诊断");
    auto q = stage::read(dir.filePath("displacement_quality.json"));
    validate(c.input, q);
    r.w = p.w;
    r.h = p.h;
    r.wkt = p.wkt;
    std::copy(p.gt, p.gt + 6, r.gt);
    ensure(qint64(p.w) * p.h <= INT_MAX, "栅格过大");
    int n = p.w * p.h;
    auto srs = p.layers.at("displacement")->GetSpatialRef();
    ensure(srs->IsProjected(), "要求投影网格");
    r.area = std::abs(p.gt[1] * p.gt[5] - p.gt[2] * p.gt[4]) * std::pow(srs->GetLinearUnits(), 2) / 1e6;
    r.period = 500 * q["observation"].toObject()["wavelengthM"].toDouble();
    ensure(r.period > 0 && r.period < 1000, "波长无效");
    auto layer = [&](QString name) { return read(p.layers.at(name).get()); };
    auto target = p.layers.at("displacement").get();
    auto registration = QString::fromUtf8(target->GetMetadataItem("AREA_OR_POINT")) == "Point" ? "Point" : "Area";
    QTemporaryDir cache;
    ensure(cache.isValid(), "无法创建临时对齐目录");
    QJsonObject alignment;
    auto external = [&](QString file, QString key, bool los = false) {
        ensure(!cancel, "已取消");
        // Warp output is Float64 and omits source metadata. Check the original first.
        File source(static_cast<GDALDataset *>(GDALOpen(file.toUtf8(), GA_ReadOnly)));
        ensure(source && source->GetRasterCount() == 1, "外部栅格必须为单波段 " + file);
        validateBand(source.get(), los);
        source.reset();
        QJsonObject info;
        auto path = los76::align(file, target, cache.filePath(key + ".tif"), info);
        alignment[key] = info;
        ensure(!cancel, "已取消");
        return aligned(path, r, los);
    };
    r.external = external(c.input, "asfLos", true);
    r.local = layer("displacement");
    Grid grade = layer("grade");
    double la = 0, ea = 0;
    int refs = 0, localRefs = 0;
    {
        auto mask = layer("mask"), reason = layer("reason"), ref = layer("reference");
        Grid x, y;
        for (int i = 0; i < n; i++) {
            if (i % p.w == 0)
                ensure(!cancel, "已取消");
            if (mask[i] != 1 || reason[i] != 5 || !(grade[i] > 0 && grade[i] <= 5) ||
                !std::isfinite(r.local[i])) {
                r.local[i] = r.external[i] = NAN;
                continue;
            }
            if (ref[i] == 1)
                ++localRefs;
            if (!std::isfinite(r.external[i])) {
                r.local[i] = r.external[i] = NAN;
                continue;
            }
            if (ref[i] == 1) {
                x << r.local[i];
                y << r.external[i];
            }
        }
        ensure(localRefs > 0, "本地参考区没有合格像元");
        ensure(!x.isEmpty(), "共同参考区为空，请检查 ASF 覆盖范围、NoData 和本地参考区");
        la = quant(x);
        ea = 1000 * quant(y);
        refs = x.size();
    }
    r.delta.resize(n);
    for (int i = 0; i < n; i++) {
        double a = r.local[i] - la, b = 1000. * r.external[i] - ea;
        r.local[i] = float(a);
        r.external[i] = float(b);
        r.delta[i] = float(a - b);
    }
    Grid dem, coh;
    if (!c.dem.isEmpty())
        dem = external(c.dem, "heightM");
    if (!c.coh.isEmpty()) {
        coh = external(c.coh, "coherence");
        for (auto v : coh)
            ensure(!std::isfinite(v) || (v >= 0 && v <= 1), "相干性越界");
    }
    analyze(r, grade, dem, coh, cancel);
    productdir::Run tmp(c.out,"S1","08_ASF_COMPARE",c.input);
    ensure(tmp.isValid(), "无法创建输出目录");
    QDir out(tmp.path());
    QJsonArray bands;
    auto save = [&](QString key, void *data, GDALDataType type, double nd) {
        ensure(!cancel, "已取消");
        QString file = key + ".tif";
        auto drv = GetGDALDriverManager()->GetDriverByName("GTiff");
        ensure(drv, "GTiff 驱动缺失");
        File d(drv->Create(out.filePath(file).toUtf8(), p.w, p.h, 1, type, nullptr));
        ensure(d && d->SetGeoTransform(p.gt) == CE_None && d->SetSpatialRef(srs) == CE_None &&
                   d->SetMetadataItem("AREA_OR_POINT", registration) == CE_None,
               "无法创建 " + file);
        auto b = d->GetRasterBand(1);
        if (type == GDT_Float32)
            b->SetUnitType("mm");
        ensure(b->SetNoDataValue(nd) == CE_None &&
                   b->RasterIO(GF_Write, 0, 0, p.w, p.h, data, p.w, p.h, type, 0, 0) == CE_None &&
                   b->FlushCache() == CE_None,
               "写入失败 " + file);
        bands.append(stage::band(file, q["polarization"].toString(), key, p.w, p.h, key == "difference_mm"));
    };
    save("difference_mm", r.delta.data(), GDT_Float32, NAN);
    save("pairedLocal_mm", r.local.data(), GDT_Float32, NAN);
    save("pairedASF_mm", r.external.data(), GDT_Float32, NAN);
    save("patchId", r.labels.data(), GDT_Int32, 0);
    QVector<uchar> levels(n);
    QVector<int> cycles(n, 0), lookup(r.patches.size() + 1);
    for (auto &v : r.patches)
        lookup[v.id] = v.cycle;
    for (int i = 0; i < n; i++) {
        if (std::isfinite(r.delta[i]))
            levels[i] = level(r.delta[i]);
        cycles[i] = lookup[r.labels[i]];
    }
    save("differenceLevel", levels.data(), GDT_Byte, 0);
    save("candidateCycle", cycles.data(), GDT_Int32, 0);
    auto header = fields();
    QByteArray bytes = "\xef\xbb\xbf";
    bytes += csv(header);
    QJsonArray features;
    for (auto &v : r.patches) {
        ensure(!cancel, "已取消");
        auto cells = row(r, v);
        bytes += csv(cells);
        QJsonObject props;
        for (int j = 0; j < header.size(); j++)
            if (!cells[j].isEmpty())
                props[header[j]] = cells[j].toDouble();
        features.append(QJsonObject{
            {"type", "Feature"},
            {"properties", props},
            {"geometry", QJsonObject{{"type", "Point"}, {"coordinates", QJsonArray{v.lon, v.lat}}}}});
    }
    writeFile(out.filePath("patches.csv"), bytes);
    stage::save(out.filePath("centers.geojson"), {{"type", "FeatureCollection"}, {"features", features}});
    QJsonObject meta{{"productType", "ASFDiagnostics"},
                     {"asfLosM", c.input},
                     {"demM", c.dem},
                     {"coherence", c.coh},
                     {"unit", "mm"},
                     {"positive", "toward_satellite"},
                     {"operation", "paired local minus paired ASF"},
                     {"timeOrder", "earlier_to_later"},
                     {"observation", q["observation"]},
                     {"polarization", q["polarization"]},
                     {"alignment76", alignment},
                     {"targetWkt", r.wkt},
                     {"targetTransform", QJsonArray{p.gt[0], p.gt[1], p.gt[2], p.gt[3], p.gt[4], p.gt[5]}},
                     {"targetRegistration", QString::fromLatin1(registration)},
                     {"referenceMethod", "independent medians on common valid reference pixels"},
                     {"localReferencePixels", localRefs},
                     {"commonReferencePixels", refs},
                     {"localReferenceMm", la},
                     {"asfReferenceMm", ea},
                     {"periodMm", r.period},
                     {"thresholdMm", c.threshold},
                     {"toleranceMm", c.tolerance},
                     {"minimumPixels", c.minimum},
                     {"supportMinimum", .8},
                     {"connectivity", "same-sign 8"},
                     {"edgeDistance", "Manhattan pixels"},
                     {"width", r.w},
                     {"height", r.h}};
    for (auto it = meta.begin(); it != meta.end(); ++it)
        r.report[it.key()] = it.value();
    distribution(r);
    stage::publish(out, "asfdiagnostic", "ASFDiagnostics", dir.filePath("displacement.qsar"), false, bands,
                   r.report);
    ensure(!cancel, "已取消");
    r.path = out.absolutePath();
    tmp.setAutoRemove(false);
}
} // namespace asf
} // namespace losprobe
