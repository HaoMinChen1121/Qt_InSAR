#pragma once
#include "domain/params/ProcessingParameters.h"
#include "sensors/NISAR/NisarFiltered.h"
#include "sensors/NISAR/RifgInput.h"
#include "domain/params/FilterParams.h"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
namespace nisar14 {
inline bool choose(QWidget *parent, QString path, FilterParams &filter,
                   UnwrappingParams &p) {
  auto root = stage::read(path);
  bool reuse = root["productType"] == "FilteredPhase";
  if (!reuse && root["productType"] != "NISAR_RIFG")
    return true;
  if (reuse && info(path).isEmpty())
    return true;
  if ((reuse ? p.mode != 1 : p.mode < 2) || (p.mode != 3 && !p.snaphu) ||
      !p.maskPath.isEmpty()) {
    QMessageBox::warning(
        parent, "NISAR",
        reuse ? "请选择雷达 · 已滤波和 SNAPHU，清空外部掩膜"
              : "请选择雷达重新滤波并解缠（SNAPHU）或仅滤波，清空外部掩膜");
    return false;
  }
  auto b = root["bands"].toArray().at(0).toObject();
  int w = b["width"].toInt(), h = b["height"].toInt();
  QDialog d(parent);
  d.setWindowTitle("NISAR · 雷达处理范围");
  d.resize(620, 280);
  QFormLayout form(&d);
  form.addRow(new QLabel(QString("输入 %1 × %2，列 行 宽 高从 0 "
                                 "开始。解缠自动分块，边缘重叠 128 像元。")
                             .arg(w)
                             .arg(h)));
  QLineEdit roi;
  QPushButton full("整景"), center("中心 2048");
  QHBoxLayout row;
  row.addWidget(&roi);
  row.addWidget(&full);
  row.addWidget(&center);
  form.addRow("相对当前输入", &row);
  QObject::connect(&full, &QPushButton::clicked,
                   [&] { roi.setText(QString("0 0 %1 %2").arg(w).arg(h)); });
  QObject::connect(&center, &QPushButton::clicked, [&] {
    int a = qMin(w, 2048), b = qMin(h, 2048);
    roi.setText(
        QString("%1 %2 %3 %4").arg((w - a) / 2).arg((h - b) / 2).arg(a).arg(b));
  });
  center.click();
  QComboBox amp;
  QLineEdit water;
  if (!reuse) {
    amp.addItems({"单位振幅 · 兼容 6.8.13", "原始复数振幅"});
    bool raw = QFileInfo(path).dir().exists("wrapped_complex.tif");
    if (!raw)
      amp.setItemText(1, "原始振幅不可用，需重新提取 H5");
    form.addRow("滤波输入", &amp);
    water.setPlaceholderText("可选，已知失相干区的列 行 宽 高，仅用于估计");
    form.addRow("独立视数样区", &water);
  }
  QLabel note("整景滤波与解缠均自动分块。解缠采用高级参数中的 "
              "NCORRLOOKS 假设值。");
  note.setWordWrap(true);
  form.addRow(&note);
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  form.addRow(&buttons);
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, [&] {
    try {
      auto r = rifg::window(roi.text(), QSize(w, h), true,
                            reuse ? 8 : filter.goldsteinWindowSize);
      if (reuse)
        p.nisarWindow = r;
      else {
        parameters::filter(filter, {{"amplitude", amp.currentIndex() == 1}, {"roi", parameters::box(r)}});
        stage::ensure(!filter.rifgAmplitude ||
                          QFileInfo(path).dir().exists("wrapped_complex.tif"),
                      "请用新版从 RIFG H5 重新提取复数数据");
        if (!water.text().trimmed().isEmpty()) {
          filter.looksWindow = rifg::window(water.text(), QSize(w, h), true, 1);
          stage::ensure(r.contains(filter.looksWindow), "估计区须在滤波范围内");
        }
      }
      d.accept();
    } catch (const std::exception &e) {
      QMessageBox::warning(&d, "参数检查", QString::fromUtf8(e.what()));
    }
  });
  return d.exec() == QDialog::Accepted;
}
} // namespace nisar14
