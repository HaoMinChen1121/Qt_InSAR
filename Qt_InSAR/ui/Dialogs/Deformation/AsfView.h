#pragma once
#include "core/Utilities/Version.h"
#include <QBuffer>

#include "algorithms/Deformation/AsfReview.h"
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QWidget>
#include <functional>
namespace losprobe {
namespace asf {
class View : public QWidget {
    QPointF center, drag;
    double zoom = 1;
    QImage scatter;
    double scale() const { return qMin(double(width()) / data->w, double(height()) / data->h) * zoom; }
    QPointF pixel(QPointF pt) const { return center + (pt - QPointF(width() / 2., height() / 2.)) / scale(); }
    QPointF screen(QPointF pt) const {
        return (pt - center) * scale() + QPointF(width() / 2., height() / 2.);
    }

  public:
    std::shared_ptr<Result> data;
    int mode = 0, selected = -1;
    double fraction = .5, span = 35;
    std::function<void(int)> pick;
    std::function<void(QString)> describe;
    View() {
        setMinimumSize(400, 240);
        setMouseTracking(true);
    }
    void home() {
        if (data)
            center = {data->w * .5, data->h * .5};
        zoom = 1;
        update();
    }
    void focusPatch(int idx) {
        if (!data || idx < 0 || idx >= data->patches.size())
            return;
        selected = idx;
        auto p = data->patches[idx];
        center = {p.peakPixel % data->w + .5, p.peakPixel / data->w + .5};
        zoom = qBound(1.,
                      qMin(double(data->w) / qMax(36, 3 * p.rect.width()),
                           double(data->h) / qMax(36, 3 * p.rect.height())),
                      256.);
        update();
    }
    void setResult(std::shared_ptr<Result> result) {
        data = result;
        selected = -1;
        home();
        scatter = QImage(720, 720, QImage::Format_RGB32);
        scatter.fill(Qt::white);
        double peak = 1;
        for (int i = 0; i < data->delta.size(); ++i)
            if (std::isfinite(data->delta[i]))
                peak = qMax(peak, double(qMax(std::abs(data->local[i]), std::abs(data->external[i]))));
        span = std::ceil(peak / 5) * 5;
        QVector<int> counts(720 * 720, 0);
        int maxN = 1;
        for (int i = 0; i < data->delta.size(); ++i)
            if (std::isfinite(data->delta[i])) {
                int x = qBound(0, int(360 + 359 * data->local[i] / span), 719),
                    y = qBound(0, int(360 - 359 * data->external[i] / span), 719);
                maxN = qMax(maxN, ++counts[y * 720 + x]);
            }
        for (int i = 0; i < counts.size(); i++)
            if (counts[i])
                scatter.setPixel(
                    i % 720, i / 720,
                    QColor::fromHsv(220 - int(210 * std::log1p(counts[i]) / std::log1p(maxN)), 210, 185)
                        .rgb());
    }
    void mousePressEvent(QMouseEvent *e) override {
        drag = e->pos();
        if (!data || mode >= 5)
            return;
        auto pt = pixel(drag);
        if (e->button() == Qt::LeftButton && pt.x() >= 0 && pt.y() >= 0 && pt.x() < data->w &&
            pt.y() < data->h) {
            int id = data->labels[int(pt.y()) * data->w + int(pt.x())];
            if (id && pick)
                pick(id);
        }
    }
    QVector<QPair<QPointF, QString>> hits;
    static double tick(double span, int count) {
        double ideal = span / qMax(1, count), base = std::pow(10., std::floor(std::log10(ideal)));
        for (double m : {1., 2., 2.5, 5., 10.})
            if (m * base >= ideal - ideal * 1e-9)
                return base * m;
        return base * 10;
    }
    static QString label(double x, double step) {
        if (std::abs(x) < step * 1e-7)
            return "0";
        int d = 0;
        while (d < 9 && std::abs(step - std::round(step)) > 1e-7) {
            step *= 10;
            ++d;
        }
        return QString::number(x, 'f', d);
    }
    void chart(QPainter &p, QRectF canvas) {
        hits.clear();
        auto q = data->report;
        const bool hist = mode == 6, cdf = mode == 7 || mode == 12, grade = mode == 11 || mode == 13;
        int n = q["paired"].toInt();
        QString title =
            QStringList{"差值直方图 · mm / 频率 %", "有符号差值 · mm / 累计 %", "平均高程 m / 斑块均差 mm",
                        "平均相干性 / 斑块均差 mm", "边界距离 px / 峰值 mm",    "可靠等级 / RMSE mm",
                        "绝对差 · mm / 累计 %",     "可靠等级 / 超限率 %"}[mode - 6];
        QVector<QPointF> pts;
        QStringList names, tips;
        if (hist || cdf) {
            auto bins = q[hist ? "histogram" : mode == 7 ? "signedCdf" : "absCdf"].toArray();
            for (int i = 0; i < bins.size(); ++i) {
                double x = hist ? (i - 50.5) * .1 : (i - (mode == 7 ? 100 : 0)) * .05,
                       y = 100. * bins[i].toInt() / n;
                pts << QPointF(x, y);
                QString range = hist ? (i == 0     ? QString("< −5")
                                        : i == 101 ? QString("≥ 5")
                                                   : QString("[%1, %2)")
                                                         .arg((i - 51) / 10., 0, 'f', 1)
                                                         .arg((i - 50) / 10., 0, 'f', 1))
                                     : QString("≤ %1").arg(x, 0, 'f', 2);
                tips << QString("%1 %2 mm   %3 像元   %4%")
                            .arg(mode == 12 ? "绝对差" : "差值")
                            .arg(range)
                            .arg(bins[i].toInt())
                            .arg(y, 0, 'f', 6);
            }
        } else if (grade) {
            auto groups = q["groups"].toObject();
            for (int i = 1; i <= 5; ++i) {
                auto g = groups["grade_" + num(i)].toObject();
                if (!g["pixels"].toInt())
                    continue;
                names << "等级 " + num(i);
                pts << QPointF(names.size(), g[mode == 11 ? "rmseMm" : "ratePct"].toDouble());
                tips << QString("等级 %1   %2 / %3 超限   %4%   RMSE %5 mm")
                            .arg(i)
                            .arg(g["excess"].toInt())
                            .arg(g["pixels"].toInt())
                            .arg(g["ratePct"].toDouble(), 0, 'f', 4)
                            .arg(g["rmseMm"].toDouble(), 0, 'f', 4);
            }
        } else
            for (auto &v : data->patches) {
                double x = mode == 8   ? v.height
                           : mode == 9 ? v.coherence
                                       : v.edge,
                       y = mode == 10 ? v.peak : v.mean;
                if (std::isfinite(x) && std::isfinite(y)) {
                    pts << QPointF(x, y);
                    tips << QString("ID %1    x %2    y %3 mm").arg(v.id).arg(x, 0, 'f', 4).arg(y, 0, 'f', 4);
                }
            }
        p.fillRect(canvas, Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        QFont font = p.font();
        font.setPixelSize(13);
        p.setFont(font);
        QColor ink("#17364b"), blue("#2776ad");
        p.setPen(ink);
        QString count =
            grade ? QString("%1 个等级 · %2 配对").arg(names.size()).arg(n)
                  : QString("%1 %2").arg(hist || cdf ? n : pts.size()).arg(hist || cdf ? "配对" : "斑块");
        p.drawText(10, 18, title);
        p.drawText(canvas.adjusted(0, 3, -10, 0), Qt::AlignRight | Qt::AlignTop, count);
        if (pts.isEmpty()) {
            p.drawText(canvas, Qt::AlignCenter, "无有效样本，请检查辅助栅格");
            return;
        }
        double lo = pts.first().x(), hi = lo, a = 0, z = 0;
        for (auto pt : pts) {
            lo = qMin(lo, pt.x());
            hi = qMax(hi, pt.x());
            a = qMin(a, pt.y());
            z = qMax(z, pt.y());
        }
        QRectF b = canvas.adjusted(70, 52, -32, -32);
        if (b.width() < 80 || b.height() < 60)
            return;
        if (lo == hi) {
            lo -= 1;
            hi += 1;
        }
        if (z == a)
            z += 1;
        double dx = tick(hi - lo, int(b.width() / 75)), dy = tick(z - a, qBound(3, int(b.height() / 24), 8));
        if (grade) {
            lo = .5;
            hi = names.size() + .5;
        } else if (hist || cdf) {
            lo = mode == 12 ? 0 : hist ? -5.1 : -5;
            hi = hist ? 5.1 : 5;
            dx = (b.width() > 670 || mode == 12) ? 1 : 2;
        } else {
            lo = std::floor(lo / dx) * dx;
            hi = std::ceil(hi / dx) * dx;
        }
        a = std::floor(a / dy) * dy;
        z = std::ceil(z / dy) * dy;
        if (cdf) {
            z = 100;
            dy = b.height() > 135 ? 20 : 25;
        }
        auto at = [&](double x, double y) {
            return QPointF(b.left() + (x - lo) / (hi - lo) * b.width(),
                           b.bottom() - (y - a) / (z - a) * b.height());
        };
        for (int i = 0; i <= qRound((z - a) / dy); i++) {
            auto y = a + i * dy;
            p.setPen(QColor("#dae5ea"));
            p.drawLine(at(lo, y), at(hi, y));
            p.setPen(ink);
            p.drawText(QRectF(0, at(lo, y).y() - 11, 63, 22), Qt::AlignRight | Qt::AlignVCenter,
                       label(y, dy) + ((cdf || hist || mode == 13) ? "%" : ""));
        }
        if (!grade)
            for (int i = int(std::ceil(lo / dx - 1e-8)); i <= int(std::floor(hi / dx + 1e-8)); ++i)
                p.drawText(QRectF(at(i * dx, 0).x() - 35, b.bottom() + 5, 70, 21), Qt::AlignCenter,
                           label(i * dx, dx));
        QPolygonF line;
        for (int i = 0; i < pts.size(); ++i) {
            auto v = pts[i], pt = at(v.x(), v.y());
            hits.append(qMakePair(pt, tips[i]));
            if (cdf)
                line << pt;
            else if (hist || grade) {
                double w = b.width() / (grade ? names.size() * 2.4 : 102.);
                p.fillRect(QRectF(pt.x() - w / 2, pt.y(), w, b.bottom() - pt.y()),
                           grade && mode == 13 ? QColor("#b96027") : blue);
                if (grade) {
                    p.setPen(ink);
                    p.drawText(QRectF(pt.x() - 45, pt.y() - 20, 90, 19), Qt::AlignCenter,
                               QString::number(v.y(), 'f', 4) + (mode == 13 ? "%" : ""));
                    p.drawText(QRectF(pt.x() - 42, b.bottom() + 5, 84, 20), Qt::AlignCenter, names[i]);
                }
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(25, 107, 155, 125));
                p.drawEllipse(pt, 2., 2.);
            }
        }
        if (cdf) {
            p.setPen(QPen(blue, 2));
            p.drawPolyline(line);
            p.setPen(ink);
            p.drawText(10, 37, "按 0.05 mm 阈值统计 · 分母为全部配对像元");
        }
        if (hist) {
            QStringList keys = {"", "biasMm", "signedP5", "signedP50", "signedP95"},
                        titles = {"零", "均值", "P5", "P50", "P95"};
            for (int i = 0; i < 5; ++i) {
                double x = q[keys[i]].toDouble();
                QColor c = QColor(QStringList{"#253745", "#b14217", "#6548a6", "#007269", "#6548a6"}[i]);
                p.setPen(QPen(c, 1.4, i ? Qt::DashLine : Qt::SolidLine));
                if (x >= lo && x <= hi)
                    p.drawLine(at(x, a), at(x, z));
                p.drawText(QRectF(i * canvas.width() / 5, 22, canvas.width() / 5, 21), Qt::AlignCenter,
                           titles[i] + " " + QString::number(x, 'f', 2));
            }
        }
    }

    QImage hd() {
        double factor = qMin(6000. / qMax(width(), height()), qMax(2., 3000. / width()));
        QImage image(QSize(qRound(width() * factor), qRound(height() * factor)), QImage::Format_RGB32);
        image.setDotsPerMeterX(11811);
        image.setDotsPerMeterY(11811);
        QPainter p(&image);
        p.scale(factor, factor);
        render(&p);
        p.end();
        return image;
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (mode >= 6 && describe) {
            double best = 1e20;
            QString tip;
            for (auto &h : hits) {
                auto d = h.first - e->localPos();
                double dist = d.x() * d.x() + ((mode >= 8 && mode <= 10) ? d.y() * d.y() : 0);
                if (dist < best) {
                    best = dist;
                    tip = h.second;
                }
            }
            describe(tip);
            return;
        }
        if (!data || mode >= 5)
            return;
        if (e->buttons() & Qt::RightButton) {
            center -= (e->localPos() - drag) / scale();
            drag = e->pos();
            update();
        }
        auto pt = pixel(e->pos());
        if (pt.x() < 0 || pt.y() < 0 || pt.x() >= data->w || pt.y() >= data->h)
            return;
        int x = int(pt.x()), y = int(pt.y()), i = y * data->w + x;
        if (describe)
            describe(QString("行 %1  列 %2   ").arg(y + 1).arg(x + 1) +
                     (std::isfinite(data->delta[i]) ? QString("本地 %1    ASF %2    差 %3 mm    斑块 %4")
                                                          .arg(data->local[i], 0, 'f', 4)
                                                          .arg(data->external[i], 0, 'f', 4)
                                                          .arg(data->delta[i], 0, 'f', 4)
                                                          .arg(data->labels[i])
                                                    : "NoData"));
    }
    void wheelEvent(QWheelEvent *e) override {
        if (!data || mode >= 5)
            return;
        auto p = pixel(e->position());
        zoom = qBound(1., zoom * (e->angleDelta().y() > 0 ? 1.35 : 1 / 1.35), 512.);
        center += p - pixel(e->position());
        update();
        e->accept();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#e4eaf0"));
        if (!data) {
            p.drawText(rect(), Qt::AlignCenter, "选择本地 LOS 产品波段，加载同影像对的 ASF LOS");
            return;
        }
        if (mode >= 6) {
            chart(p, rect());
            return;
        }
        if (mode == 5) {
            int n = qMin(width() - 120, height() - 62);
            QRect b((width() - n) / 2, 25, n, n);
            p.drawImage(b, scatter);
            p.setPen(QPen(Qt::darkGray, 1, Qt::DashLine));
            p.drawLine(b.bottomLeft(), b.topRight());
            p.setPen(Qt::black);
            p.drawText(8, 18, QString("ASF ↑   ±%1 mm    对数密度    虚线 y=x").arg(span));
            p.drawText(8, height() - 7, "本地 LOS →  (mm)");
            for (int j = 0; j <= 4; j++) {
                QString v = num(span * (j * .5 - 1));
                p.drawText(b.left() + j * n / 4 - 10, b.bottom() + 16, v);
                p.drawText(b.left() - 44, b.bottom() - j * n / 4, v);
            }
            return;
        }
        QImage img(size(), QImage::Format_RGB32);
        img.fill(QColor("#e4eaf0"));
        static const QRgb palette[] = {0,          0xff13764e, 0xff70ba65, 0xffefd349,
                                       0xffef882c, 0xffd43136, 0xff9033b5, 0xff45086d};
        double step = 1. / scale();
        auto start = pixel({.5, .5});
        for (int y = 0; y < height(); y++) {
            int iy = int(std::floor(start.y() + y * step));
            if (iy < 0 || iy >= data->h)
                continue;
            auto line = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < width(); x++) {
                int ix = int(std::floor(start.x() + x * step));
                if (ix < 0 || ix >= data->w)
                    continue;
                int i = iy * data->w + ix;
                double d = data->delta[i];
                if (!std::isfinite(d))
                    continue;
                if (mode == 4) {
                    line[x] = palette[level(d)];
                    continue;
                }
                double v = mode == 3 ? d
                                     : ((mode == 0 ? x < width() * fraction : mode == 1) ? data->local[i]
                                                                                         : data->external[i]);
                double t = qBound(-1., v / (mode == 3 ? data->cfg.threshold : 35.), 1.);
                line[x] = qRgb(247 - 215 * qMax(0., -t) - 50 * qMax(t, 0.), 249 - 195 * std::abs(t),
                               252 - 65 * qMax(0., -t) - 210 * qMax(t, 0.));
            }
        }
        p.drawImage(0, 0, img);
        if (mode == 0) {
            p.setPen(QPen(Qt::black, 2));
            p.drawLine(int(width() * fraction), 0, int(width() * fraction), height());
        }
        p.fillRect(0, 0, width(), 23, QColor(255, 255, 255, 220));
        p.setPen(Qt::black);
        p.drawText(6, 17,
                   QStringList{"本地 ← 卷帘 → ASF   ±35 mm", "本地 ±35 mm", "ASF ±35 mm",
                               "本地 − ASF  ±" + num(data->cfg.threshold) + " mm",
                               "|差| mm  绿≤0.5  浅绿≤1  黄≤2  橙≤5  红≤10  紫≤20  深紫>20"}[mode]);
        if (selected >= 0) {
            auto v = data->patches[selected];
            auto a = screen({v.peakPixel % data->w + .5, v.peakPixel / data->w + .5});
            p.setPen(QPen(QColor("#ffad00"), 2));
            p.drawEllipse(a, 9, 9);
            p.drawText(a + QPointF(10, -10), "#" + num(v.id));
        }
    }
};
inline QString reportHtml(const Result &r) {
    auto q = r.report, o = q["observation"].toObject();
    auto esc = [](QString s) { return s.isEmpty() ? QString("—") : s.toHtmlEscaped(); };
    auto f = [](double v, int d = 4) { return QString::number(v, 'f', d); };
    auto val = [&](QString k) { return f(q[k].toDouble()); };
    auto row = [](QStringList cols) { return "<tr><td>" + cols.join("</td><td>") + "</td></tr>"; };
    auto table = [](QStringList cols) {
        return "<table><thead><tr><th>" + cols.join("</th><th>") + "</th></tr></thead><tbody>";
    };
    QString end = "</tbody></table>";
    QString s = R"HTML(<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>ASF 差异质量报告</title>
<style>body{font:15px/1.55 "Microsoft YaHei",sans-serif;color:#17364b;max-width:1060px;margin:3% auto;padding:0 3%;overflow-wrap:anywhere}h1{border-top:6px solid #166785;padding-top:12px}h2{font-size:19px;color:#126377}table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}th,td{text-align:right;border-bottom:1px solid #dbe4ee;padding:6px}th:first-child,td:first-child{text-align:left}th{background:#e0eef4}figure{margin:20px 0;break-inside:avoid}img{width:100%}aside{padding:12px;background:#eff7fa;border-left:4px solid #008276}button{float:right}tr{break-inside:avoid}h2{break-after:avoid}@page{size:A4 portrait;margin:13mm}@media print{button{display:none}body{font-size:9pt;padding:0;margin:0}td,th{padding:3px}section{break-before:page}figure{margin:6mm 0}thead{display:table-header-group}}</style>
<button onclick="window.print()">打印 / 另存为 PDF</button><h1>LOS 观测一致性 · ASF 差异质量报告</h1>)HTML";
    s += "产品 " + esc(QDir(r.path).dirName()) + " · 生成版本 " + esc(q["softwareVersion"].toString()) +
         " · 报告版本 " + INSAR_VERSION + " · " + esc(q["created"].toString());
    for (QString k : QStringList{"master", "slave"})
        s += "<br>" + QString(k == "master" ? "主影像 " : "辅影像 ") + esc(o[k + "Time"].toString()) + " · " +
             esc(o[k + "Id"].toString());
    s += "<br>ASF 来源 " + esc(QFileInfo(q["asfLosM"].toString()).fileName()) + " · " +
         esc(q["polarization"].toString());
    int n = q["paired"].toInt(), ex = q["anomalies"].toInt();
    s += "<p>早至晚，LOS 正向朝卫星。两产品分别扣除 " + num(q["commonReferencePixels"].toInt()) +
         " 个共同参考像元的中位数（本地 " + val("localReferenceMm") + " mm，ASF " + val("asfReferenceMm") +
         " mm），再计算本地减 ASF。</p>";
    s += table({"配对像元", "偏差 mm", "平均绝对差 mm", "均方根差 mm", "绝对差 P95 mm", "最大绝对差 mm"}) +
         row({num(n), val("biasMm"), val("maeMm"), val("rmseMm"), val("p95AbsMm"), val("maxAbsMm")}) + end;
    s += "<p></p><aside>" + f(100. * (n - ex) / n) + "% 的配对像元绝对差不超过 " + num(r.cfg.threshold) +
         " mm。超限 " + num(ex) + " 像元，面积 " + val("areaKm2") +
         " km²。统计反映共同基准下的产品一致性，无法单独确定地表形变精度或共有误差来源。</aside>";
    s += "<h2>绝对差分级</h2>" + table({"区间 mm", "像元数", "面积 km²", "占比 %", "累计 %"});
    int i = 0, sum = 0;
    for (QString k : QStringList{"[0, 0.5]", "(0.5, 1]", "(1, 2]", "(2, 5]", "(5, 10]", "(10, 20]", ">20"}) {
        int m = q["levels"].toArray().at(i++).toInt();
        sum += m;
        s += row({k, num(m), f(m * r.area), f(100. * m / n, 6), f(100. * sum / n, 6)});
    }
    s += end + "<h2>可靠等级与超限率</h2>" +
         table({"等级", "配对数", "偏差 mm", "均方根差 mm", "超限像元", "组内超限率 %"});
    auto groups = q["groups"].toObject();
    for (int j = 1; j <= 5; j++) {
        auto g = groups["grade_" + num(j)].toObject();
        if (!g["pixels"].toInt())
            continue;
        s += row({num(j), num(g["pixels"].toInt()), f(g["biasMm"].toDouble()), f(g["rmseMm"].toDouble()),
                  num(g["excess"].toInt()), f(g["ratePct"].toDouble())});
    }
    s += end + "<p>超限率按该等级全部配对像元计算。报告始终覆盖全图，不受表格筛选影响。</p>";
    View v;
    v.resize(1000, 345);
    v.setResult(std::make_shared<Result>(r));
    auto embed = [&](int m) {
        v.mode = m;
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        ensure(v.hd().save(&buf, "PNG"), "诊断图表编码失败");
        s += "<figure><img alt='诊断图表' src='data:image/png;base64," +
             QString::fromLatin1(bytes.toBase64()) + "'></figure>";
    };
    s += "<section><h2>共同配对范围与差值空间分布</h2>上图为本地减 "
         "ASF（蓝负、红正，色限为阈值），下图为绝对差等级。灰色为无配对数据。";
    v.resize(1000, 545);
    embed(3);
    embed(4);
    v.resize(1000, 345);
    s += "</section>";
    s += "<section><h2>差值分布与累计概率</h2>直方图箱宽 0.1 mm，两端分别汇总小于 −5 和大于等于 5 mm "
         "的样本。分位数取有符号差值。";
    embed(6);
    embed(7);
    embed(12);
    s += "</section><section><h2>可靠等级与边界距离</h2>";
    embed(11);
    embed(13);
    embed(10);
    s += "</section><section><h2>异常斑块 Top 20 · 按最大绝对差降序</h2>";
    int edge = 0, single = 0;
    for (auto &p : r.patches) {
        edge += p.edge == 1;
        single += p.count == 1;
    }
    s += "同号八邻域共 " + num(r.patches.size()) + " 个斑块，紧邻边界 " + num(edge) + " 个，单像元 " +
         num(single) + " 个。边距为至无效区或图边的最小曼哈顿距离（像元）。<p>整周 " + f(r.period, 5) +
         " mm，非零整周容差 ±" + val("toleranceMm") + " mm，至少 " + num(q["minimumPixels"].toInt()) +
         " 个像元且支持率 ≥80%。候选 " + num(q["candidates"].toInt()) + " 个，仅供复核。</p>";
    s += table({"ID", "像元", "km²", "质心经度", "质心纬度", "均差 mm", "峰值 mm", "边距", "候选周数"});
    auto top = r.patches;
    std::stable_sort(top.begin(), top.end(), [](const Patch &a, const Patch &b) { return a.peak > b.peak; });
    for (int j = 0; j < qMin(20, top.size()); ++j) {
        auto &p = top[j];
        s += row({num(p.id), num(p.count), f(p.count * r.area), f(p.lon, 6), f(p.lat, 6), f(p.mean),
                  f(p.peak), num(p.edge), num(p.cycle)});
    }
    s += end + "</section>";
    for (QString prefix : QStringList{"height_", "coh"}) {
        bool first = true;
        for (auto k : groups.keys())
            if (k.startsWith(prefix)) {
                if (first) {
                    s += "<section><h2>" + QString(prefix == "coh" ? "相干性" : "高程") + "分组</h2>";
                    embed(prefix == "coh" ? 9 : 8);
                    s += table({"分组下限", "配对数", "偏差 mm", "均方根差 mm"});
                    first = false;
                }
                auto g = groups[k].toObject();
                s += row({esc(k.section('_', -1)), num(g["pixels"].toInt()), f(g["biasMm"].toDouble()),
                          f(g["rmseMm"].toDouble())});
            }
        if (!first)
            s += end + "</section>";
    }
    return s + "</html>";
}

} // namespace asf
} // namespace losprobe
