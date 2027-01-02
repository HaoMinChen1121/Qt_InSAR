#pragma once
#include "sensors/ALOS/AlosFlow.h"
#include "ui/Radar/AlosAspect.h"
#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QPainter>
#include <QSlider>
#include <QVBoxLayout>
namespace alosui {
inline void review(QWidget *owner, QString path) {
  auto root = stage::read(path), meta = root["alos"].toObject();
  stage::ensure(root["productType"].toString() == "ALOS1_IFG",
                "请先选择干涉图 alos.qsar");
  auto report = stage::read(QFileInfo(path).dir().filePath("report.json"));
  auto base = meta["baseIFG"].toString();
  int w = meta["width"].toInt(), h = meta["height"].toInt();
  stage::ensure(w > 0 && h > 0, "无效尺寸");
  double scale = spacing(meta).ratio();
  QSize size = QSize(w, std::max(1, qRound(h * scale)))
                   .scaled(880, 510, Qt::KeepAspectRatio);
  int nx = size.width(), ny = size.height();
  auto load = [&](QString file) {
    alos::pair690::Dataset d(
        (GDALDataset *)GDALOpen(
            QFileInfo(file).dir().filePath("wrapped_phase_rad.tif").toUtf8(),
            GA_ReadOnly),
        GDALClose);
    std::vector<float> z(nx * ny);
    stage::ensure(
        nx && ny && d && d->GetRasterXSize() == w && d->GetRasterYSize() == h &&
            d->GetRasterBand(1) &&
            d->GetRasterBand(1)->RasterIO(GF_Read, 0, 0, w, h, z.data(), nx, ny,
                                          GDT_Float32, 0, 0) == CE_None,
        "无法读取同网格干涉相位，请检查基础成果路径");
    QImage im(size, QImage::Format_RGB32);
    for (int i = 0; i < nx * ny; i++)
      im.setPixel(
          i % nx, i / nx,
          std::isfinite(z[i])
              ? QColor::fromHsv(
                    (qRound(180 + z[i] * 57.29578) % 360 + 360) % 360, 230, 245)
                    .rgb()
              : qRgb(215, 218, 221));
    return im;
  };
  auto after = load(path), before = base.isEmpty() ? after : load(base);
  QDialog dlg(owner);
  dlg.setWindowTitle(base.isEmpty() ? "常高干涉图 · 基础配准"
                                    : "左侧常高 · 右侧 DEM 差分（灰色为无效）");
  QVBoxLayout layout(&dlg);
  QLabel canvas;
  QSlider slider(Qt::Horizontal);
  slider.setRange(0, nx);
  slider.setValue(nx / 2);
  QCheckBox points(
      "基础控制点残差（像元） · 绿色 < 0.8，红色 ≥ 0.8，圆越大残差越大");
  points.setChecked(true);
  layout.addWidget(&canvas);
  layout.addWidget(&slider);
  slider.setVisible(!base.isEmpty());
  layout.addWidget(&points);
  auto draw = [&]() {
    auto pic = QPixmap::fromImage(after);
    QPainter p(&pic);
    if (!base.isEmpty()) {
      int x = slider.value();
      if (x)
        p.drawImage(0, 0, before, 0, 0, x, ny);
      p.setPen(Qt::white);
      p.drawLine(x, 0, x, ny);
    }
    if (points.isChecked())
      for (auto item : report["controls"].toArray()) {
        auto t = item.toArray();
        if (t.size() != 6)
          continue;
        double err = t.at(5).toDouble(), r = 3 + std::min(9., err * 8);
        p.setPen(Qt::black);
        p.setBrush(err < .8 ? Qt::green : Qt::red);
        p.drawEllipse(QPointF((.5 + t.at(0).toDouble()) * (nx - 1),
                              (.5 + t.at(1).toDouble()) * (ny - 1)),
                      r, r);
      }
    p.end();
    canvas.setPixmap(pic);
  };
  QObject::connect(&slider, &QSlider::valueChanged, &dlg, draw);
  QObject::connect(&points, &QCheckBox::toggled, &dlg, draw);
  draw();
  dlg.exec();
}
} // namespace alosui
