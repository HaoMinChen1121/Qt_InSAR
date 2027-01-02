#pragma once
#include "algorithms/Deformation/LosProbe.h"
#include <ogrsf_frmts.h>
#include <gdal_alg.h>
#include <atomic>
namespace losprobe {
struct Zone {
    QString name, wkt;
};
struct Limits {
    int grade = 1, bins = 80;
    double zero = 2, limit = 2, lo = -40, hi = 40;
    bool filter = false;
};
inline QString regionNumber(double x) { return std::isfinite(x) ? QString::number(x, 'g', 17) : QString(); }
struct Distribution {
    int n = 0, below = 0, above = 0;
    QVector<int> freq;
    QStringList values;
    void compute(QVector<double> &a, const Limits &l) {
        freq.fill(0, l.bins);
        n = a.size();
        if (!n) {
            while (values.size() < 13)
                values << QString();
            return;
        }
        double mean = 0, m2 = 0;
        int count = 0;
        for (double x : a) {
            double d = x - mean;
            mean += d / ++count;
            m2 += d * (x - mean);
            if (x < l.lo)
                ++below;
            else if (x > l.hi)
                ++above;
            else
                ++freq[qBound(0, int((x - l.lo) / (l.hi - l.lo) * l.bins), l.bins - 1)];
        }
        std::sort(a.begin(), a.end());
        auto pct = [&](double f) {
            double i = f * (n - 1);
            int k = int(i);
            return a[k] + (i - k) * (a[qMin(k + 1, n - 1)] - a[k]);
        };
        double median = pct(.5);
        values << regionNumber(mean) << regionNumber(median) << regionNumber(std::sqrt(m2 / n));
        for (double f : {0., .02, .05, .25, .75, .95, .98, 1.})
            values << regionNumber(pct(f));
        for (auto &x : a)
            x = std::abs(x - median);
        std::sort(a.begin(), a.end());
        values << regionNumber(pct(.5)) << regionNumber(100. * (n - below - above) / n);
    }
};
struct RegionResult {
    Zone zone;
    Distribution series[4];
    int hitCount = 0;
    int total = 0, valid = 0, positive = 0, negative = 0, nearZero = 0, outliers = 0;
    double area = 0;
    QStringList metrics;
};
inline QStringList regionFields() {
    return {"区内像元", "筛选前有效数", "样本数",  "有效面积 km²", "样本占区 %", "均值 mm", "中位数 mm",
            "总体σ mm", "最小 mm",      "P2",      "P5",           "P25",        "P75",     "P95",
            "P98",      "最大 mm",      "MAD mm",  "入箱 %",       "正 km²",     "负 km²",  "近零 km²",
            "正 %",     "负 %",         "近零 %",  "差值 Bias mm", "MAE mm",     "RMSE mm", "|差| P95 mm",
            "超阈值数", "超阈值 km²",   "超阈值 %"};
}
inline QStringList seriesNames() { return {"本地", "配对本地", "推算 ASF", "本地 − ASF"}; }
inline QStringList regionRow(const RegionResult &r, int k) {
    auto &s = r.series[k];
    QStringList row = {regionNumber(r.total), regionNumber(r.valid), regionNumber(s.n),
                       regionNumber(s.n * r.area), regionNumber(r.total ? 100. * s.n / r.total : NAN)};
    row += s.values;
    if (!k && s.n) {
        for (int v : {r.positive, r.negative, r.nearZero})
            row << regionNumber(v * r.area);
        for (int v : {r.positive, r.negative, r.nearZero})
            row << regionNumber(100. * v / s.n);
    } else
        for (int i = 0; i < 6; i++)
            row << QString();
    row += r.metrics;
    while (row.size() < regionFields().size())
        row << QString();
    return row;
}
inline RegionResult analyzeRegion(Product &p, Zone z, Limits l, const std::atomic_bool &cancel,
                                  int channel = -1, int from = 0, int to = 0,
                                  QVector<uchar> *hits = nullptr) {
    ensure(l.lo < l.hi && l.bins >= 1 && l.bins <= 512 && l.zero >= 0 && l.limit >= 0 && l.grade >= 1 &&
               l.grade <= 5,
           "统计参数无效");
    RegionResult r;
    r.zone = z;
    auto srs = p.layers.at("displacement")->GetSpatialRef();
    ensure(srs && srs->IsProjected(), "面积统计需要投影坐标 LOS");
    r.area = std::abs(p.gt[1] * p.gt[5] - p.gt[2] * p.gt[4]) * std::pow(srs->GetLinearUnits(), 2) / 1e6;
    std::unique_ptr<GDALDataset, Close> roi;
    if (!z.wkt.isEmpty()) {
        OGRGeometry *raw = nullptr;
        ensure(OGRGeometryFactory::createFromWkt(z.wkt.toUtf8().constData(), nullptr, &raw) == OGRERR_NONE,
               "无法解析研究区");
        std::unique_ptr<OGRGeometry> g(raw);
        auto type = wkbFlatten(g->getGeometryType());
        ensure((type == wkbPolygon || type == wkbMultiPolygon) && !g->IsEmpty() && g->IsValid(),
               "需要有效面或多面，请检查自交");
        roi.reset(GetGDALDriverManager()->GetDriverByName("MEM")->Create("", p.w, p.h, 1, GDT_Byte, nullptr));
        ensure(roi && roi->SetGeoTransform(p.gt) == CE_None, "无法创建研究区掩膜");
        int b = 1;
        double burn = 1;
        OGRGeometryH geom = OGRGeometry::ToHandle(g.get());
        ensure(GDALRasterizeGeometries(roi.get(), 1, &b, 1, &geom, nullptr, nullptr, &burn, nullptr, nullptr,
                                       nullptr) == CE_None,
               "研究区栅格化失败");
    }
    QVector<double> a[4], buf[5];
    QVector<uchar> selected(p.w, 1);
    QStringList keys = {"displacement", "mask", "grade", "reason", "difference"};
    ensure(!p.imported||l.grade==1,"独立位移没有质量等级，请将等级阈值设为 1，仅按有效像元统计");
    bool compare = p.layers.count("difference") && std::isfinite(p.offset);
    double sum = 0, absSum = 0, squares = 0;
    for (int y = 0; y < p.h; y++) {
        ensure(!cancel, "已取消");
        if (roi) {
            ensure(roi->GetRasterBand(1)->RasterIO(GF_Read, 0, y, p.w, 1, selected.data(), p.w, 1, GDT_Byte,
                                                   0, 0) == CE_None,
                   "区域读取失败");
            if (!selected.contains(1))
                continue;
        }
        for (int i = 0; i < (p.imported ? 1 : compare ? 5 : 4); i++) {
            auto band = p.layers.at(keys[i])->GetRasterBand(1);
            buf[i].resize(p.w);
            ensure(band->RasterIO(GF_Read, 0, y, p.w, 1, buf[i].data(), p.w, 1, GDT_Float64, 0, 0) == CE_None,
                   "读取失败 " + keys[i]);
            int has = 0;
            double nd = band->GetNoDataValue(&has);
            if (has)
                for (auto &v : buf[i])
                    if (v == nd)
                        v = NAN;
        }
        for (int x = 0; x < p.w; x++)
            if (selected[x]) {
                ++r.total;
                double v = buf[0][x];
                if (!std::isfinite(v) || (!p.imported && (buf[1][x] != 1 || buf[3][x] != 5 || !(buf[2][x] >= l.grade))))
                    continue;
                ++r.valid;
                if (l.filter && (v < l.lo || v > l.hi))
                    continue;
                if (hits) {
                    double value = v;
                    if (channel) {
                        if (!compare || !std::isfinite(buf[4][x]))
                            continue;
                        double d = buf[4][x];
                        value = channel == 1 ? v + p.offset : channel == 2 ? v + p.offset - d : d;
                    }
                    if (value >= l.lo && value <= l.hi) {
                        int binIndex = qBound(0, int((value - l.lo) / (l.hi - l.lo) * l.bins), l.bins - 1);
                        if (binIndex >= from && binIndex <= to) {
                            (*hits)[y * p.w + x] = 1;
                            ++r.hitCount;
                        }
                    }
                    continue;
                }
                a[0] << v;
                if (v > l.zero)
                    ++r.positive;
                else if (v < -l.zero)
                    ++r.negative;
                else
                    ++r.nearZero;
                if (compare && std::isfinite(buf[4][x])) {
                    double d = buf[4][x];
                    a[1] << (v + p.offset);
                    a[2] << (v + p.offset - d);
                    a[3] << d;
                    sum += d;
                    absSum += std::abs(d);
                    squares += d * d;
                    if (std::abs(d) > l.limit)
                        ++r.outliers;
                }
            }
    }
    int n = a[3].size();
    for (int i = 0; i < 4; i++) {
        ensure(!cancel, "已取消");
        if (i == 3 && n) {
            for (double v : a[3])
                a[0] << std::abs(v);
            std::sort(a[0].begin(), a[0].end());
            double j = .95 * (n - 1);
            int k = int(j);
            r.metrics << regionNumber(sum / n) << regionNumber(absSum / n)
                      << regionNumber(std::sqrt(squares / n))
                      << regionNumber(a[0][k] + (j - k) * (a[0][qMin(k + 1, n - 1)] - a[0][k]))
                      << regionNumber(r.outliers) << regionNumber(r.outliers * r.area)
                      << regionNumber(100. * r.outliers / n);
        }
        r.series[i].compute(a[i], l);
        a[i].clear();
    }
    return r;
}
inline QVector<Zone> importZones(QString file, QString wkt) {
    std::unique_ptr<GDALDataset, Close> ds(
        static_cast<GDALDataset *>(GDALOpenEx(file.toUtf8(), GDAL_OF_VECTOR, nullptr, nullptr, nullptr)));
    ensure(ds && ds->GetLayerCount(), "矢量打开失败");
    auto layer = ds->GetLayer(0);
    ensure(layer && layer->GetSpatialRef(), "缺少坐标系，请检查 .prj");
    OGRSpatialReference src(*layer->GetSpatialRef()), dst;
    ensure(dst.SetFromUserInput(wkt.toUtf8()) == OGRERR_NONE, "投影无效");
    for (auto s : {&src, &dst})
        s->SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation, decltype(&OCTDestroyCoordinateTransformation)> ct(
        OGRCreateCoordinateTransformation(&src, &dst), OCTDestroyCoordinateTransformation);
    ensure(bool(ct), "坐标转换不可用");
    QVector<Zone> zones;
    while (auto raw = layer->GetNextFeature()) {
        std::unique_ptr<OGRFeature> f(raw);
        auto g = f->GetGeometryRef();
        ensure(g && g->transform(ct.get()) == OGRERR_NONE, "矢量坐标转换失败");
        int i = f->GetFieldIndex("name");
        QString name = i >= 0 ? QString::fromUtf8(f->GetFieldAsString(i)) : QString();
        zones.append(Zone{name.isEmpty() ? QString("ROI-%1").arg(f->GetFID()) : name,
                          QString::fromStdString(g->exportToWkt())});
    }
    ensure(!zones.isEmpty(), "矢量为空");
    return zones;
}
} // namespace losprobe
