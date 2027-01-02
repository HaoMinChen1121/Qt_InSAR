#include <memory>
#include "sensors/NISAR/NisarRunwCompare.h"
#pragma once
#include "sensors/NISAR/NisarRun.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QLabel>
#include <QHash>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QProgressDialog>
#include <memory>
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
  QHash<QLineEdit *, QPushButton *> browseButtons;
  auto field = [&](QString name, QString value, int type) {
    auto row = new QHBoxLayout;
    auto edit = new QLineEdit(value);
    row->addWidget(edit);
    if (type) {
      auto browse = new QPushButton(QStringLiteral("浏览…"));
      browse->setAutoDefault(false);
      row->addWidget(browse);
      browse->setEnabled(edit->isEnabled());
      browseButtons.insert(edit, browse);
      QObject::connect(browse, &QPushButton::clicked, &d, [&, edit, type] {
        auto path = type == 2 ? QFileDialog::getExistingDirectory(&d)
                              : QFileDialog::getOpenFileName(&d);
        if (!path.isEmpty()) {
          edit->setText(path);
          emit edit->editingFinished();
        }
      });
    }
    form->addRow(name, row);
    return edit;
  };
  auto mode = new QComboBox;
  mode->addItems({"HDF5 产品清单", "GUNW / RUNW / RIFG", "RSLC 双景窗口试验",
                  "LOS 验证 B − A（同格网、同基准、同符号、mm）",
                  "原通用图层加载","NISAR · 官方 RUNW 对比"});
  form->addRow("任务", mode);
  auto a = field("A  主产品 / 早景 / LOS", {}, 1);
  auto b = field("B  晚景 / 对照 LOS", {}, 1);
  auto dest = field("输出父目录", QDir::homePath(), 2);
  auto band = new QComboBox;
  band->addItems({"A", "B"});
  auto pol = new QComboBox;
  pol->addItems({"HH", "VV", "HV", "VH", "RH", "RV", "LH", "LV"});
  auto threshold = new QDoubleSpinBox;
  threshold->setRange(0, 1);
  threshold->setDecimals(3);
  threshold->setSingleStep(.05);
  threshold->setValue(.30);
  auto channels = new QHBoxLayout;
  channels->addWidget(band);
  channels->addWidget(new QLabel("极化"));
  channels->addWidget(pol);
  channels->addWidget(new QLabel("最低相干性"));
  channels->addWidget(threshold);
  form->addRow("频率", channels);
  auto sign = new QComboBox;
  sign->addItems({"请选择符号（朝向卫星为正）", "+λ / 4π", "−λ / 4π"});
  form->addRow("相位转 LOS", sign);
  auto roi = field("参考区  列 行 宽 高（从 0 开始）", {}, 0);
  roi->setPlaceholderText("留空保留原基准，点 120 80，矩形 120 80 20 20，多框用英文分号分隔");
  auto options = new QHBoxLayout;
  auto reference = new QComboBox;
  reference->addItems({"保留原基准 / 手动输入","高相干候选区","最大连通域中位数","指定连通域编号"});
  auto dem = new QLineEdit;
  dem->setPlaceholderText("可选，同格网 DEM（米）");
  auto pick = new QPushButton("选择 DEM");
  options->addWidget(reference);
  auto holder = new QWidget;
  auto inner = new QHBoxLayout(holder);
  inner->setContentsMargins(0,0,0,0);
  inner->addWidget(dem);
  inner->addWidget(pick);
  options->addWidget(holder);
  form->addRow("基准与高程诊断",options);
  QObject::connect(pick,&QPushButton::clicked,&d,[&]{
    auto path=QFileDialog::getOpenFileName(&d,"同格网 DEM",{},"GeoTIFF (*.tif *.tiff)");
    if(!path.isEmpty())dem->setText(path);
  });
  auto windowRow = new QHBoxLayout;
  auto spin = [&](QString label, int low, int high, int initial) {
    auto box = new QSpinBox;
    box->setRange(low, high);
    box->setValue(initial);
    windowRow->addWidget(new QLabel(label));
    windowRow->addWidget(box);
    return box;
  };
  auto row = spin("行", 0, 99999999, 1024);
  auto col = spin("列", 0, 99999999, 1024);
  auto side = spin("边长", 64, 2048, 512);
  form->addRow("RSLC 窗口（从 0 开始）", windowRow);
  auto hint = new QLabel;
  hint->setWordWrap(true);
  form->addRow(hint);
  auto history = new QPushButton("打开历史结果（report.json / .qsar）…");
  auto run = new QPushButton("执行");
  auto buttons = new QHBoxLayout;
  buttons->addWidget(history);
  buttons->addWidget(run);
  form->addRow(buttons);
  auto log = new QPlainTextEdit;
  log->setReadOnly(true);
  log->setPlainText("原生 HDF5。先查清单，再选择处理任务。RSLC "
                    "仅作平移配准试验，未去平地及地形。");
  form->addRow(log);
  QString result, kind;
  QFutureWatcher<QJsonObject> watcher;
  std::unique_ptr<QProgressDialog> comparing;
  auto stopCompare=std::make_shared<std::atomic_bool>(false);
  QObject::connect(history, &QPushButton::clicked, &d, [&] {
    const QString path = QFileDialog::getOpenFileName(
        &d, "打开历史结果", dest->text(), "NISAR 项目 (report.json *.qsar)");
    if (QFileInfo(path).fileName().compare("report.json",Qt::CaseInsensitive)==0){
      log->setPlainText("正在检查成果格网并生成目录…");
      d.setEnabled(false);
      watcher.setFuture(QtConcurrent::run([path]() -> QJsonObject {
        try{return {{"qsar",catalog(path)}};}
        catch(const std::exception& e){return {{"error",QString::fromUtf8(e.what())}};}
        catch(...){return {{"error","历史成果读取失败"}};}
      }));
    }else if (!path.isEmpty()) {
      result = path;
      d.accept();
    }
  });
  auto sync = [&] {
    int i = mode->currentIndex();
    bool los = i == 1 && kind != "RIFG";
    for (auto edit : {b, dest}) {
      bool enabled = edit == b ? i == 2 || i == 3 || i == 5 : i > 0 && i != 4;
      edit->setEnabled(enabled);
      browseButtons.value(edit)->setEnabled(enabled);
    }
    band->setEnabled(i == 1 || i == 2);
    pol->setEnabled(band->isEnabled());
    threshold->setEnabled(i == 1);
    reference->setEnabled(los);
    holder->setEnabled(los && kind=="GUNW");
    int basis=reference->currentIndex();
    roi->setEnabled(los && (basis==0||basis==3));
    roi->setPlaceholderText(basis==3?"请输入正整数连通域编号":"点 120 80，矩形 120 80 20 20，多框用英文分号分隔，留空保留原基准");
    sign->setEnabled(los);
    for (auto box : {row, col, side})
      box->setEnabled(i == 2);
    hint->setText(i == 0 ? "选择主产品 HDF5 文件，查看可用频率与极化。" :
      i == 2 ? "A 早于 B。仅试验平移配准，未去平地及地形。" :
      i == 3 ? "输入同格网、同基准、同符号的 LOS 毫米栅格，计算 B − A。" :
      i == 4 ? "选择要加载的通用图层。" :
      i == 5 ? "A 自主 unwrapped.qsar，B 官方 RUNW 的 nisar.qsar。两者均需新版雷达轴信息。" :
      !los ? "RIFG 仅输出缠绕相位与相干性，无需 LOS 符号。" :
      "GUNW / RUNW 请根据相位约定选择转换符号，保证朝向卫星为正。");
  };
  QObject::connect(reference,QOverload<int>::of(&QComboBox::currentIndexChanged),&d,[&]{roi->clear();sync();});
  auto identify = [&] {
    kind.clear();
    if (mode->currentIndex() == 1 && QFileInfo(a->text()).isFile()) {
      try { kind = Reader(a->text()).kind; }
      catch (const std::exception &) { /* execute reports input errors */ }
    }
    sync();
  };
  QObject::connect(a, &QLineEdit::textChanged, &d, [&] {
    kind.clear();
    sign->setCurrentIndex(0);
    sync();
  });
  QObject::connect(a, &QLineEdit::editingFinished, &d, identify);
  QObject::connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged),
                   &d, identify);
  sync();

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
    if (i == 1 && kind.isEmpty()) identify();
    if ((i == 2 || i == 3 || i == 5) && b->text().trimmed().isEmpty()) {
      log->setPlainText("请选择 B 文件");
      return;
    }
    if (i && dest->text().trimmed().isEmpty()) {
      log->setPlainText("请选择输出父目录");
      return;
    }
    if (i == 1 && (kind == "GUNW" || kind == "RUNW") && !sign->currentIndex()) {
      log->setPlainText("请先选择相位转 LOS 的符号（朝向卫星为正）");
      sign->setFocus();
      return;
    }
    QString x = a->text(), y = b->isEnabled() ? b->text() : QString(), out = dest->text();
    QString params = band->currentText() + " " + pol->currentText() + " " +
                     QString::number(threshold->value());
    QString ref = roi->isEnabled() ? roi->text() : QString();
    if(reference->isEnabled()){
      if(reference->currentIndex()==1)ref="auto";
      if(reference->currentIndex()==2)ref="all";
      if(reference->currentIndex()==3)ref="cc "+ref;
    }
    QString elevation=holder->isEnabled()?dem->text().trimmed():QString();
    QString window = i == 2 ? QString("%1 %2 %3").arg(row->value()).arg(col->value()).arg(side->value()) : QString();
    int s = !sign->isEnabled() ? 0 : sign->currentIndex() == 2 ? -1 : sign->currentIndex();
    log->setPlainText("处理中，请等待完成…");
    if(i==5){
      stopCompare->store(false);
      comparing.reset(new QProgressDialog("按斜距和零多普勒时刻匹配 RUNW…","取消对比",0,0,&d));
      comparing->setWindowModality(Qt::WindowModal);
      QObject::connect(comparing.get(),&QProgressDialog::canceled,&d,[stopCompare]{stopCompare->store(true);});
      comparing->show();
      run->setEnabled(false);history->setEnabled(false);
    }else d.setEnabled(false);
    watcher.setFuture(QtConcurrent::run([=]() -> QJsonObject {
      try {
        if(i==5)return nisar14::compareRunw(x,y,out,stopCompare.get());
        return execute(i, x, y, out, params, s, ref, window, elevation);
      } catch (const std::exception &e) {
        return {{"error", QString::fromUtf8(e.what())}};
      } catch (...) {
        return {{"error", "处理失败"}};
      }
    }));
  });
  QObject::connect(&watcher, &QFutureWatcher<QJsonObject>::finished, &d, [&] {
    comparing.reset();
    run->setEnabled(true);history->setEnabled(true);
    d.setEnabled(true);
    auto info = watcher.result();
    log->setPlainText(QString::fromUtf8(QJsonDocument(info).toJson()));
    if (info.contains("error")) {
      log->setPlainText("处理失败，请检查输入文件与参数。\n" + info["error"].toString());
      return;
    }
    if (info.contains("qsar")) {
      result = info["qsar"].toString();
      if (!result.isEmpty()) d.accept();
      return;
    }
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
  stopCompare->store(true);
  watcher.waitForFinished();
  return result;
}
} // namespace nisar68
