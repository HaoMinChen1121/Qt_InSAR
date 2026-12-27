#pragma once
#include "algorithms/LosRegion.h"
#include <QPainter>
#include <QWidget>
namespace losprobe {
class RegionPlot : public QWidget {
  public:
    QVector<RegionResult> data;
    Limits limits;
    int index = 0, kind = 0;
    bool overlay = false;
    void renderChart(QPainter &p, QSize sz) {
        p.fillRect(QRect(QPoint(), sz), Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor("#314860"));
        if (index < 0 || index >= data.size()) {
            p.drawText(rect(), Qt::AlignCenter, "选择可见 LOS 波段，点击全图或绘制研究区");
            return;
        }
        auto l = limits;
        QFont f = p.font();
        f.setPixelSize(13);
        p.setFont(f);
        QString title =
            seriesNames()[kind] + QString("   |   %1 箱    等级 ≥ %2    %3    近零 ±%4 mm    |差| > %5 mm")
                                      .arg(l.bins)
                                      .arg(l.grade)
                                      .arg(l.filter ? "按本地范围筛选" : "全值统计")
                                      .arg(l.zero)
                                      .arg(l.limit);
        p.drawText(12, 17, title);
        double peak = 0;
        int x = 12, y = 38;
        auto color = [](int i) { return QColor::fromHsv((210 + 137 * i) % 360, 205, 177); };
        for (int i = 0; i < data.size(); ++i)
            if (i == index || overlay) {
                const auto &s = data[i].series[kind];
                for (int count : s.freq)
                    if (s.n)
                        peak = qMax(peak, 100. * count / s.n);
                QString name = QString("%1 · %2  n=%3  箱外 %4")
                                   .arg(i + 1)
                                   .arg(data[i].zone.name.left(20))
                                   .arg(s.n)
                                   .arg(s.below + s.above);
                int w = p.fontMetrics().horizontalAdvance(name) + 32;
                if (x + w > sz.width()) {
                    x = 12;
                    y += 19;
                }
                p.setPen(color(i));
                p.drawText(x, y, name);
                x += w;
            }
        QRectF box(62, y + 12, sz.width() - 95, sz.height() - y - 48);
        p.setPen(QColor("#314860"));
        if (box.height() < 40) {
            p.drawText(20, sz.height() - 8, "请扩大图窗或减少叠加区域");
            return;
        }
        if (!peak) {
            p.drawText(box, Qt::AlignCenter, "区间内无样本");
            return;
        }
        peak = std::ceil(peak * 100) / 100;
        for (int i = 0; i <= 4; i++) {
            double yy = box.bottom() - box.height() * i / 4;
            p.setPen(QColor("#dae3ec"));
            p.drawLine(QPointF(box.left(), yy), QPointF(box.right(), yy));
            p.setPen(QColor("#314860"));
            p.drawText(QRectF(0, yy - 10, 58, 20), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(peak * i / 4, 'g', 3) + "%");
            double xx = box.left() + box.width() * i / 4;
            p.drawText(QRectF(xx - 40, box.bottom() + 2, 80, 18), Qt::AlignCenter,
                       num(l.lo + (l.hi - l.lo) * i / 4));
        }
        p.drawText(QRectF(0, box.bottom() + 18, sz.width(), 18), Qt::AlignCenter,
                   "位移或差值 (mm)  ·  频率按各组全部样本计算");
        if (l.lo < 0 && l.hi > 0) {
            double xx = box.left() - box.width() * l.lo / (l.hi - l.lo);
            p.setPen(QPen(Qt::gray, 1, Qt::DashLine));
            p.drawLine(QPointF(xx, box.top()), QPointF(xx, box.bottom()));
        }
        for (int i = 0; i < data.size(); ++i)
            if (i == index || overlay) {
                const auto &s = data[i].series[kind];
                if (!s.n)
                    continue;
                auto c = color(i);
                p.setPen(QPen(c, i == index ? 2 : 1));
                c.setAlpha(overlay ? 32 : 150);
                QPolygonF line;
                for (int j = 0; j < l.bins; j++) {
                    double dx = box.width() / l.bins, xx = box.left() + dx * j,
                           h = box.height() * 100 * s.freq[j] / s.n / peak;
                    p.fillRect(QRectF(xx, box.bottom() - h, dx, h), c);
                    line << QPointF(xx, box.bottom() - h) << QPointF(xx + dx, box.bottom() - h);
                }
                p.drawPolyline(line);
            }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        renderChart(p, size());
    }
};
} // namespace losprobe
