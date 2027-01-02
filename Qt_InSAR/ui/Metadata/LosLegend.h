#pragma once
#include <QPainter>
#include <QStringList>
#include <QWidget>

class LosLegend final : public QWidget
{
public:
    QString band;
    double limit = 0;
    LosLegend() { setMinimumWidth(300); }
    QSize sizeHint() const override { return QSize(310, 72); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        QRect r = rect().adjusted(6, 0, -6, 0);
        int mid = r.center().y();
        if (band == "differencelevel") {
            p.drawText(r.left(), mid - 14, "绝对差等级（mm）");
            QStringList colors = {"#13764e", "#70ba65", "#efd349", "#ef882c", "#d43136", "#9033b5", "#45086d"},
                        labels = {"≤0.5", "≤1", "≤2", "≤5", "≤10", "≤20", ">20"};
            for (int i = 0; i < 7; i++) {
                int w = r.width() / 7, x = r.left() + i * w;
                p.fillRect(x, mid - 7, w, 13, QColor(colors[i]));
                p.drawText(QRect(x, mid + 6, w, 23), Qt::AlignCenter, labels[i]);
            }
            return;
        }
        if (band == "patchid" || band == "candidatecycle") {
            p.drawText(r, Qt::AlignCenter,
                       band == "patchid" ? "同号八邻域 · 斑块 ID" : "疑似整周 · 有符号周数");
            return;
        }
        bool diff = band == "difference_mm";
        QLinearGradient g(r.left(), 0, r.right(), 0);
        g.setColorAt(0, QColor("#2166ac"));
        g.setColorAt(.5, Qt::white);
        g.setColorAt(1, QColor("#b2182b"));
        p.fillRect(r.left(), mid - 6, r.width(), 12, g);
        auto row = r;
        row.setBottom(mid - 7);
        p.drawText(row, Qt::AlignLeft | Qt::AlignVCenter, diff ? "本地偏低" : "远离卫星");
        p.drawText(row, Qt::AlignCenter, diff ? "本地 − ASF (mm)" : "LOS (mm)");
        p.drawText(row, Qt::AlignRight | Qt::AlignVCenter, diff ? "本地偏高" : "接近卫星");
        row = r;
        row.setTop(mid + 7);
        QString t = limit > 0 ? QString::number(limit, 'g', 5) : QString();
        p.drawText(row, Qt::AlignLeft | Qt::AlignVCenter, "−" + t);
        p.drawText(row, Qt::AlignCenter, "0");
        p.drawText(row, Qt::AlignRight | Qt::AlignVCenter, "+" + t);
    }
};
