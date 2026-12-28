#pragma once
#include "algorithms/AsfReview.h"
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
    void mouseMoveEvent(QMouseEvent *e) override {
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
            QRectF b(72, 38, width() - 104, height() - 80);
            if (b.width() < 50 || b.height() < 30)
                return;
            p.fillRect(b, Qt::white);
            QString t = QStringList{"有符号差值 mm · 频率 %（两端为溢出箱）",
                                    "有符号差值 mm · 累计 %（含两端）",
                                    "斑块平均高程 m / 均差 mm",
                                    "斑块平均相干性 / 均差 mm",
                                    "斑块最近边界距离 px / 最大绝对差 mm",
                                    "可靠等级 / 全部配对 RMSE mm"}[mode - 6];
            QVector<QPointF> pts;
            double lo = 0, hi = 1, a = 0, z = 0;
            if (mode <= 7) {
                auto bins = data->report["histogram"].toArray();
                double sum = 0;
                for (int i = 0; i < bins.size(); i++) {
                    double n = bins[i].toInt();
                    sum += n;
                    pts << QPointF(-5.05 + i * .1,
                                   100 * (mode == 7 ? sum : n) / data->report["paired"].toInt());
                }
            } else if (mode == 11) {
                auto g = data->report["groups"].toObject();
                for (int i = 1; i <= 5; i++) {
                    auto v = g["grade_" + num(i)].toObject();
                    if (!v.isEmpty())
                        pts << QPointF(i, v["rmseMm"].toDouble());
                }
            } else
                for (const auto &v : data->patches) {
                    double x = mode == 8 ? v.height : mode == 9 ? v.coherence : v.edge;
                    if (std::isfinite(x))
                        pts << QPointF(x, mode == 10 ? v.peak : v.mean);
                }
            p.drawText(12, 21, t + "   n=" + num(mode <= 7 ? data->report["paired"].toInt() : pts.size()));
            if (pts.isEmpty()) {
                p.drawText(b, Qt::AlignCenter, "没有有效样本，请检查辅助数据");
                return;
            }
            lo = hi = pts.first().x();
            for (auto v : pts) {
                lo = qMin(lo, v.x());
                hi = qMax(hi, v.x());
                a = qMin(a, v.y());
                z = qMax(z, v.y());
            }
            if (mode == 11) {
                lo = 0;
                hi = 6;
            }
            if (lo == hi) {
                lo--;
                hi++;
            }
            if (a == z)
                z++;
            auto at = [&](double x, double y) {
                return QPointF(b.left() + (x - lo) / (hi - lo) * b.width(),
                               b.bottom() - (y - a) / (z - a) * b.height());
            };
            int steps = mode == 11 ? 6 : 4;
            for (int i = 0; i <= steps; i++) {
                double u = double(i) / steps, x = lo + u * (hi - lo), y = a + u * (z - a);
                p.setPen(QColor("#cedbe4"));
                p.drawLine(at(lo, y), at(hi, y));
                p.setPen(Qt::black);
                p.drawText(QRectF(0, at(lo, y).y() - 11, 68, 22), Qt::AlignCenter,
                           QString::number(y, 'g', 4));
                p.drawText(QRectF(at(x, a).x() - 32, b.bottom() + 4, 64, 22), Qt::AlignCenter,
                           QString::number(x, 'g', 4));
            }
            p.setPen(QPen(QColor("#166498"), 1.6));
            QPolygonF line;
            for (auto v : pts) {
                auto pt = at(v.x(), v.y());
                if (mode == 7)
                    line << pt;
                else if (mode == 6 || mode == 11) {
                    double w = b.width() / (mode == 6 ? 102 : 12);
                    p.fillRect(QRectF(pt.x() - w / 2, pt.y(), w, b.bottom() - pt.y()), QColor("#4284b6"));
                } else
                    p.drawEllipse(pt, 1.3, 1.3);
            }
            if (mode == 7)
                p.drawPolyline(line);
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
} // namespace asf
} // namespace losprobe
