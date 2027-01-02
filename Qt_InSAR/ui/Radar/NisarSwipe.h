#pragma once
#include "sensors/NISAR/NisarFiltered.h"
#include "ui/Radar/NisarDisplay.h"
#include <QDialog>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <functional>
#include <gdal_priv.h>
#include <memory>
namespace nisar14 {
class PhasePair : public QWidget {
  using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
  DS src{nullptr, GDALClose}, dst{nullptr, GDALClose};
  QRect roi;
  QImage before, after;
  int line = 0, percent = 50;
  std::vector<float> a, b;
  QRect area() const {
    QRect frame = rect().adjusted(8, 25, -8, -200);
    QRect area(QPoint(), roi.size().scaled(frame.size(), Qt::KeepAspectRatio));
    area.moveCenter(frame.center());
    return area;
  }
  static bool ok(float v) { return std::abs(v) <= 3.141594f; }
  static std::vector<float> read(DS &d, QRect r, QSize size) {
    std::vector<float> v(size.width() * size.height());
    auto band = d->GetRasterBand(1);
    stage::ensure(band->RasterIO(GF_Read, r.x(), r.y(), r.width(), r.height(),
                                 v.data(), size.width(), size.height(),
                                 GDT_Float32, 0, 0) == CE_None,
                  "相位读取失败");
    int has = 0;
    auto nd = band->GetNoDataValue(&has);
    if (has)
      for (auto &x : v)
        if (x == float(nd))
          x = NAN;
    return v;
  }
  static QImage preview(DS &d, QRect r) {
    QSize s = r.size();
    if (s.width() > 1400 || s.height() > 1000)
      s.scale(1400, 1000, Qt::KeepAspectRatio);
    s = s.expandedTo(QSize(1, 1));
    auto v = read(d, r, s);
    QImage im(s, QImage::Format_RGB32);
    for (int i = 0; i < int(v.size()); i++)
      im.setPixel(i % s.width(), i / s.width(),
                  ok(v[i]) ? nisarView::nisarPixel(
                                 nisarView::NisarStyle::Wrapped, v[i], 0, 1)
                           : qRgb(37, 43, 52));
    return im;
  }

public:
  std::function<void(int)> change;
  explicit PhasePair(QString path) {
    auto file = QFileInfo(path);
    auto root = stage::read(path);
    auto meta = info(path);
    auto parent = provenance::resolve(file.dir(), root, "source");
    if (!QFileInfo(parent).isFile())
      parent = provenance::resolve(file.dir(), root, "sourceProduct");
    auto win = meta["radarWindow"].toArray();
    stage::ensure(win.size() == 4 &&
                      stage::read(parent)["productType"] == "NISAR_RIFG",
                  "请选择 NISAR filtered.qsar，并保持上游 RIFG 路径可用");
    roi = QRect(win[0].toInt(), win[1].toInt(), win[2].toInt(), win[3].toInt());
    GDALAllRegister();
    src.reset(
        (GDALDataset *)GDALOpen(layer(parent, "phase").toUtf8(), GA_ReadOnly));
    dst.reset(
        (GDALDataset *)GDALOpen(layer(path, "phase").toUtf8(), GA_ReadOnly));
    stage::ensure(src && dst && src->GetRasterCount() == 1 &&
                      dst->GetRasterCount() == 1 && roi.isValid() &&
                      QRect(0, 0, src->GetRasterXSize(), src->GetRasterYSize())
                          .contains(roi) &&
                      roi.size() ==
                          QSize(dst->GetRasterXSize(), dst->GetRasterYSize()) &&
                      roi.width() <= 1000000,
                  "相位文件与处理窗口不匹配");
    before = preview(src, roi);
    after = preview(dst, QRect(QPoint(), roi.size()));
    setMinimumSize(560, 440);
    setLine(roi.center().y());
  }
  QRect windowRect() const { return roi; }
  void setLine(int y) {
    stage::ensure(y >= roi.top() && y <= roi.bottom(), "剖面越界");
    auto v =
        read(src, QRect(roi.x(), y, roi.width(), 1), QSize(roi.width(), 1));
    b = read(dst, QRect(0, y - roi.y(), roi.width(), 1), QSize(roi.width(), 1));
    a.swap(v);
    line = y;
    update();
  }
  void split(int n) {
    percent = n;
    update();
  }
  void mousePressEvent(QMouseEvent *e) override {
    auto r = area();
    if (r.contains(e->pos()) && change)
      change(roi.y() +
             int((e->pos().y() - r.y() + .5) * roi.height() / r.height()));
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.fillRect(rect(), QColor("#18222f"));
    p.setPen(Qt::white);
    p.drawText(12, 17,
               "左侧  滤波前                                      右侧  滤波后 "
               "           点击影像切换剖面行");
    auto r = area();
    p.drawImage(r, after);
    p.save();
    int cut = r.width() * percent / 100;
    p.setClipRect(r.x(), r.y(), cut, r.height());
    p.drawImage(r, before);
    p.restore();
    p.drawLine(r.x() + cut, r.top(), r.x() + cut, r.bottom());
    int y = r.y() + int((line - roi.y() + .5) * r.height() / roi.height());
    p.setPen(QPen(Qt::black, 3));
    p.drawLine(r.left(), y, r.right(), y);
    p.setPen(Qt::white);
    p.drawLine(r.left(), y, r.right(), y);
    QRect chart(54, height() - 158, width() - 80, 126);
    p.setPen(QColor("#657789"));
    p.drawRect(chart);
    p.drawLine(chart.left(), chart.center().y(), chart.right(),
               chart.center().y());
    p.setPen(Qt::white);
    p.drawText(16, chart.top() + 6, "+π");
    p.drawText(16, chart.bottom(), "−π");
    p.drawText(chart.left(), height() - 9,
               QString("列 %1 → %2    ·    第 %3 行    ·    缠绕相位 (rad)    "
                       "·    缺失或跨 ±π 时断线")
                   .arg(roi.x())
                   .arg(roi.right())
                   .arg(line));
    auto curve = [&](const std::vector<float> &v, QColor c, int x,
                     QString label) {
      p.setPen(c);
      p.drawText(x, chart.top() - 10, label);
      QPainterPath path;
      for (int i = 0; i < int(v.size()); ++i)
        if (ok(v[i])) {
          QPointF pt(chart.x() +
                         i * double(chart.width()) / qMax(1, roi.width() - 1),
                     chart.y() + chart.height() * (.5 - v[i] / 6.283185307));
          if (i && ok(v[i - 1]) && std::abs(v[i] - v[i - 1]) < 3.141593)
            path.lineTo(pt);
          else
            path.moveTo(pt);
        }
      p.drawPath(path);
    };
    curve(a, QColor("#55ccff"), 54, "滤波前");
    curve(b, QColor("#ffb344"), 150, "滤波后");
  }
};
inline void swipe(QWidget *parent) {
  auto path = QFileDialog::getOpenFileName(parent, "选择 NISAR 滤波产品", {},
                                           "QSAR (filtered.qsar)");
  if (path.isEmpty())
    return;
  try {
    QDialog d(parent);
    d.setWindowTitle("NISAR · 相位卷帘与同步剖面");
    d.resize(1100, 800);
    QVBoxLayout layout(&d);
    PhasePair pair(path);
    layout.addWidget(&pair, 1);
    QSlider slider(Qt::Horizontal);
    slider.setRange(0, 100);
    slider.setValue(50);
    QSpinBox spin;
    auto r = pair.windowRect();
    spin.setRange(r.top(), r.bottom());
    spin.setValue(r.center().y());
    QHBoxLayout controls;
    controls.addWidget(new QLabel("卷帘"));
    controls.addWidget(&slider);
    controls.addWidget(new QLabel("原始雷达行（从 0 开始）"));
    controls.addWidget(&spin);
    layout.addLayout(&controls);
    pair.change = [&](int y) { spin.setValue(y); };
    QObject::connect(&slider, &QSlider::valueChanged, &pair, &PhasePair::split);
    QObject::connect(
        &spin, QOverload<int>::of(&QSpinBox::valueChanged), &d, [&](int y) {
          try {
            pair.setLine(y);
          } catch (const std::exception &e) {
            QMessageBox::warning(&d, "剖面", QString::fromUtf8(e.what()));
          }
        });
    d.exec();
  } catch (const std::exception &e) {
    QMessageBox::warning(parent, "NISAR", QString::fromUtf8(e.what()));
  }
}
} // namespace nisar14
