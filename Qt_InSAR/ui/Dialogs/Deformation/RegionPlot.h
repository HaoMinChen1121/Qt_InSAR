#pragma once
#include "algorithms/Deformation/LosRegion.h"
#include <QPainter>
#include <QMouseEvent>
#include <QToolTip>
#include <QWidget>
#include <functional>
namespace losprobe {
inline double tick261(double d) {
    double u = std::pow(10., std::floor(std::log10(qMax(d, 1e-12))));
    for (double k : {1., 2., 2.5, 5., 10.})
        if (k * u >= d)
            return k * u;
    return 10 * u;
}
class RegionPlot : public QWidget {
    QRectF box;
    int drag = -1;
    int bin(double x) const {
        return qBound(0, int((x - box.left()) / box.width() * limits.bins), limits.bins - 1);
    }

  public:
    QVector<RegionResult> data;
    Limits limits;
    int index = 0, kind = 0, style = 0, first = -1, last = -1;
    bool overlay = false, mean = true, median = true, zero = true;
    std::function<void(int, int)> select;
    RegionPlot() { setMouseTracking(true); }
    static QColor color(int i) { return QColor::fromHsv((210 + 137 * i) % 360, 195, 169); }
    double edge(int j) const { return limits.lo + (limits.hi - limits.lo) * j / limits.bins; }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::RightButton) {
            if (select)
                select(-1, -1);
            return;
        }
        if (e->button() == Qt::LeftButton && style < 3 && box.contains(e->pos()))
            drag = bin(e->x());
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (drag < 0 || box.isEmpty())
            return;
        int j = bin(e->x()), a = drag;
        drag = -1;
        if (select)
            select(qMin(j, a), qMax(j, a));
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (style == 3 || !box.contains(e->pos()))
            return;
        int j = bin(e->x());
        QString tip =
            QString("[%1, %2%3 mm").arg(num(edge(j)), num(edge(j + 1)), j + 1 == limits.bins ? "]" : ")");
        for (int i = 0; i < data.size(); i++)
            if (overlay || i == index) {
                const auto &s = data[i].series[kind];
                if (!s.n)
                    continue;
                int sum = s.below;
                for (int k = 0; k <= j; k++)
                    sum += s.freq[k];
                tip += QString("\n%1   %2 像元   %3%   累计 %4%")
                           .arg(data[i].zone.name)
                           .arg(s.freq[j])
                           .arg(100. * s.freq[j] / s.n, 0, 'f', 3)
                           .arg(100. * sum / s.n, 0, 'f', 3);
            }
        QToolTip::showText(e->globalPos(), tip, this);
    }
    void renderChart(QPainter &p, QSize sz, bool live = false) {
        if (live)
            box = {};
        p.fillRect(QRect(QPoint(), sz), Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        QColor ink("#253e55");
        p.setPen(ink);
        QFont f = p.font();
        f.setPixelSize(14);
        p.setFont(f);
        if (index < 0 || index >= data.size()) {
            p.drawText(QRect(QPoint(), sz), Qt::AlignCenter, "选择可见 LOS 波段，点击全图或绘制研究区");
            return;
        }
        auto l = limits;
        QString title =
            seriesNames()[kind] + "   ·   " +
            QStringList{"频率 (%)", "频数 (像元)", "累计频率 (%)", "箱线图 (最小值至最大值)"}[style] +
            QString("   等级 ≥ %1   %2").arg(l.grade).arg(l.filter ? "按本地范围筛选" : "全值统计");
        if (style != 3)
            title += QString("   %1 箱").arg(l.bins);
        p.drawText(10, 18, title);
        QVector<int> ids;
        double peak = 0, low = l.lo, high = l.hi;
        int x = 10, y = 40;
        for (int i = 0; i < data.size(); i++)
            if (i == index || overlay) {
                ids << i;
                const auto &s = data[i].series[kind];
                if (s.n) {
                    for (int n : s.freq)
                        peak = qMax(peak, style == 1 ? double(n) : 100. * n / s.n);
                    if (style == 3) {
                        low = qMin(low, s.values[3].toDouble());
                        high = qMax(high, s.values[10].toDouble());
                    }
                }
                QString label = (i == index ? QString("● ") : QString()) + data[i].zone.name.left(18) +
                                QString("  n=%1").arg(s.n);
                if (style != 3)
                    label += QString("  箱外 %1").arg(s.below + s.above);
                int dx = p.fontMetrics().horizontalAdvance(label) + 20;
                if (x + dx > sz.width()) {
                    x = 10;
                    y += 20;
                }
                p.setPen(color(i));
                p.drawText(x, y, label);
                x += dx;
            }
        const auto &active = data[index].series[kind];
        if (active.n && style != 3 && (mean || median)) {
            y += 20;
            QString text;
            if (mean)
                text += "均值 " + QString::number(active.values[0].toDouble(), 'f', 3) + " mm    ";
            p.setPen(QColor("#bc520a"));
            p.drawText(10, y, text);
            if (median) {
                p.setPen(QColor("#7134bc"));
                p.drawText(12 + p.fontMetrics().horizontalAdvance(text), y,
                           "中位数 " + QString::number(active.values[1].toDouble(), 'f', 3) + " mm");
            }
        }
        QRectF b(76, y + 12, sz.width() - 116, sz.height() - y - 56);
        p.setPen(ink);
        if (b.height() < 45) {
            p.drawText(10, sz.height() - 5, "请放大图窗或关闭叠加");
            return;
        }
        auto X = [&](double v) { return b.left() + b.width() * (v - low) / (high - low); };
        double step = tick261((high - low) / qMax(2, int(b.width() / 85)));
        for (double t = std::ceil(low / step) * step; t <= high + step * 1e-8; t += step) {
            p.drawText(QRectF(X(t) - 42, b.bottom() + 3, 84, 20), Qt::AlignCenter,
                       QString::number(std::abs(t) < step * 1e-7 ? 0 : t, 'g', 7));
        }
        p.drawText(QRectF(0, b.bottom() + 23, sz.width(), 20), Qt::AlignCenter,
                   kind == 3 ? "本地 − ASF (mm)" : "LOS 位移 (mm)   正值朝向卫星");
        auto mark = [&](double v, QColor c, Qt::PenStyle pen) {
            if (v >= low && v <= high) {
                p.setPen(QPen(c, 1.6, pen));
                p.drawLine(QPointF(X(v), b.top()), QPointF(X(v), b.bottom()));
            }
        };
        if (style == 3) {
            double dy = b.height() / ids.size();
            int row = 0;
            for (int i : ids) {
                double cy = b.top() + dy * (row++ + .5);
                auto &s = data[i].series[kind];
                p.setPen(color(i));
                p.drawText(QRectF(0, cy - 10, 72, 20), Qt::AlignCenter, data[i].zone.name.left(8));
                if (!s.n)
                    continue;
                auto v = [&](int k) { return X(s.values[k].toDouble()); };
                double h = qMin(14., dy * .3);
                p.drawLine(QPointF(v(3), cy), QPointF(v(10), cy));
                QRectF bar(v(6), cy - h, v(7) - v(6), 2 * h);
                p.fillRect(bar, color(i).lighter(170));
                p.drawRect(bar);
                for (int k : {3, 1, 10})
                    p.drawLine(QPointF(v(k), cy - h), QPointF(v(k), cy + h));
            }
            if (zero)
                mark(0, ink, Qt::DashLine);
            return;
        }
        if (style == 2)
            peak = 100;
        if (!peak) {
            p.drawText(b, Qt::AlignCenter, "范围内无样本");
            return;
        }
        if (live)
            box = b;
        double dy = style == 2 ? 25 : tick261(peak / qBound(2, int(b.height() / 36), 6));
        if (style == 1)
            dy = std::ceil(dy);
        double top = std::ceil(peak / dy) * dy;
        auto Y = [&](double v) { return b.bottom() - b.height() * v / top; };
        for (int i = 0; i * dy <= top + dy * .01; i++) {
            double yy = Y(i * dy);
            p.setPen(QColor("#dce6ef"));
            p.drawLine(QPointF(b.left(), yy), QPointF(b.right(), yy));
            p.setPen(ink);
            p.drawText(QRectF(0, yy - 10, 70, 20), Qt::AlignRight | Qt::AlignVCenter,
                       num(i * dy) + (style == 1 ? "" : "%"));
        }
        for (int i : ids) {
            const auto &s = data[i].series[kind];
            if (!s.n)
                continue;
            QColor c = color(i);
            p.setPen(QPen(c, index == i ? 2 : 1.3));
            c.setAlpha(overlay ? 34 : 120);
            QPolygonF line;
            int sum = s.below;
            for (int j = 0; j < l.bins; j++) {
                double a = X(edge(j)), end = X(edge(j + 1));
                if (style == 2) {
                    line << QPointF(a, Y(100. * sum / s.n)) << QPointF(end, Y(100. * sum / s.n));
                    sum += s.freq[j];
                    line << QPointF(end, Y(100. * sum / s.n));
                    continue;
                }
                double yy = Y(style == 1 ? s.freq[j] : 100. * s.freq[j] / s.n);
                p.fillRect(QRectF(a, yy, end - a, b.bottom() - yy), c);
                line << QPointF(a, yy) << QPointF(end, yy);
            }
            p.drawPolyline(line);
        }
        if (zero)
            mark(0, ink, Qt::DashLine);
        if (active.n && mean)
            mark(active.values[0].toDouble(), QColor("#bc520a"), Qt::DashLine);
        if (active.n && median)
            mark(active.values[1].toDouble(), QColor("#7134bc"), Qt::DotLine);
        if (first >= 0)
            p.fillRect(QRectF(X(edge(first)), b.top(), X(edge(last + 1)) - X(edge(first)), b.height()),
                       QColor(255, 155, 0, 65));
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        renderChart(p, size(), true);
    }
};
} // namespace losprobe
