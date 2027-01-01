#pragma once
#include "../algorithms/NisarRun.h"
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtConcurrent>

namespace nisar68 {
inline QString open(QWidget *parent) {
  QDialog d(parent);
  d.setWindowTitle(QStringLiteral("NISAR  •  产品与干涉分析（实验）"));
  d.resize(920, 690);
  auto form = new QFormLayout(&d);
  auto field = [&](QString name, QString value, int type) {
    auto row = new QHBoxLayout;
    auto edit = new QLineEdit(value);
    row->addWidget(edit);
    if (type) {
      auto browse = new QPushButton(QStringLiteral("浏览…"));
      browse->setAutoDefault(false);
      row->addWidget(browse);
      QObject::connect(browse, &QPushButton::clicked, &d, [&, edit, type] {
        auto path = type == 2 ? QFileDialog::getExistingDirectory(&d)
                              : QFileDialog::getOpenFileName(&d);
        if (!path.isEmpty())
          edit->setText(path);
      });
    }
    form->addRow(name, row);
    return edit;
  };
  auto mode = new QComboBox;
  mode->addItems({"HDF5 产品清单", "GUNW / RUNW / RIFG", "RSLC 双景窗口试验",
                  "LOS 验证 B − A（同格网、同基准、同符号、mm）",
                  "原通用图层加载"});
  form->addRow("任务", mode);
  auto a = field("A  主产品 / 早景 / LOS", {}, 1);
  auto b = field("B  晚景 / 对照 LOS", {}, 1);
  auto dest = field("输出父目录", QDir::homePath(), 2);
  auto fp = field("频率 极化 相干阈值", "A HH 0.30", 0);
  auto sign = new QComboBox;
  sign->addItems({"请选择符号（朝向卫星为正）", "+λ / 4π", "−λ / 4π"});
  form->addRow("相位转 LOS", sign);
  auto roi = field("参考区  列 行 宽 高（从 0 开始）", {}, 0);
  auto win = field("RSLC  起始行 列 边长", "1024 1024 512", 0);
  auto run = new QPushButton("执行");
  form->addRow(run);
  auto log = new QPlainTextEdit;
  log->setReadOnly(true);
  log->setPlainText("原生 HDF5。先查清单，再选择处理任务。RSLC "
                    "仅作平移配准试验，未去平地及地形。");
  form->addRow(log);
  auto sync = [=] {
    int i = mode->currentIndex();
    b->setEnabled(i == 2 || i == 3);
    fp->setEnabled(i == 1 || i == 2);
    roi->setEnabled(i == 1);
    sign->setEnabled(i == 1);
    win->setEnabled(i == 2);
    dest->setEnabled(i > 0 && i < 4);
  };
  QObject::connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged),
                   &d, sync);
  sync();
  QString result;
  QFutureWatcher<QJsonObject> watcher;
  QObject::connect(run, &QPushButton::clicked, &d, [&] {
    int i = mode->currentIndex();
    if (a->text().isEmpty()) {
      log->setPlainText("请选择 A");
      return;
    }
    if (i == 4) {
      result = a->text();
      d.accept();
      return;
    }
    QString x = a->text(), y = b->text(), out = dest->text(),
            params = fp->text(), ref = roi->text(), window = win->text();
    int s = sign->currentIndex() == 2 ? -1 : sign->currentIndex();
    log->setPlainText("处理中，请等待完成…");
    run->setEnabled(false);
    watcher.setFuture(QtConcurrent::run([=]() -> QJsonObject {
      try {
        return execute(i, x, y, out, params, s, ref, window);
      } catch (const std::exception &e) {
        return {{"error", QString::fromUtf8(e.what())}};
      } catch (...) {
        return {{"error", "处理失败"}};
      }
    }));
  });
  QObject::connect(&watcher, &QFutureWatcher<QJsonObject>::finished, &d, [&] {
    run->setEnabled(true);
    auto info = watcher.result();
    log->setPlainText(QString::fromUtf8(QJsonDocument(info).toJson()));
    auto file = info["display"].toString();
    if (!file.isEmpty()) {
      auto files = info["files"].toObject();
      if (files.isEmpty())
        files["B_minus_A_mm"] = file;
      auto keys = files.keys();
      bool selected = false;
      auto key = QInputDialog::getItem(
          &d, "NISAR", "选择要加载的地图图层，取消可继续查看报告", keys,
          qMax(0, keys.indexOf("los_mm")), false, &selected);
      if (selected) {
        result = files[key].toString();
        d.accept();
      }
    }
  });
  d.exec();
  watcher.waitForFinished();
  return result;
}
} // namespace nisar68
