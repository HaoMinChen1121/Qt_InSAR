#pragma once
#include "../algorithms/SceneJobs.h"
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
namespace compute {
inline QString ram() {
  auto m = sceneJobs::memory();
  double gb = 1073741824.;
  return m.total ? QString("内存 %1 / %2 GB  ·  可用 %3 GB（已用 %4%）")
                       .arg((m.total - m.available) / gb, 0, 'f', 1)
                       .arg(m.total / gb, 0, 'f', 1)
                       .arg(m.available / gb, 0, 'f', 1)
                       .arg(100 * (m.total - m.available) / m.total)
                 : QString("内存未知");
}
inline QString hardware() {
  int cores = 0;
  QString model;
#ifdef Q_OS_WIN
  model =
      QSettings("HKEY_LOCAL_"
                "MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                QSettings::NativeFormat)
          .value("ProcessorNameString")
          .toString();
  DWORD len = 0;
  GetLogicalProcessorInformation(nullptr, &len);
  std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> a(
      len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
  if (len && GetLogicalProcessorInformation(a.data(), &len))
    for (auto &v : a)
      cores += v.Relationship == RelationProcessorCore;
#else
  QFile f("/proc/cpuinfo");
  QSet<QByteArray> ids;
  QByteArray pkg;
  if (f.open(QIODevice::ReadOnly))
    for (auto l : f.readAll().split('\n')) {
      auto value = l.mid(l.indexOf(':') + 1).trimmed();
      if (l.startsWith("model name"))
        model = value;
      if (l.startsWith("physical id"))
        pkg = value;
      if (l.startsWith("core id"))
        ids.insert(pkg + "/" + value);
    }
  cores = ids.size();
#endif
  return model.trimmed() + QString("\n物理核心 %1     逻辑处理器 %2")
                               .arg(cores ? QString::number(cores) : "未知")
                               .arg(QThread::idealThreadCount());
}
inline void settings(QWidget *parent) {
  QDialog d(parent);
  d.setWindowTitle("计算资源设置");
  QFormLayout form(&d);
  form.addRow(new QLabel(hardware()));
  auto info = new QLabel(ram());
  form.addRow(info);
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &d, [=] { info->setText(ram()); });
  timer.start(1000);
  Policy p = policy();
  QCheckBox multi("启用多线程计算"), automatic("自动调节解缠并行数"),
      clean("成功后清理解缠缓存"), resume("复用已校验分块，支持断点续算"),
      gpu("尝试 CUDA 相位提取（实验性，失败回退 CPU）");
  form.addRow(&multi);
  form.addRow(&automatic);
  auto spin = [&](QString name, int min, int max) {
    auto s = new QSpinBox;
    s->setRange(min, max);
    if (!min)
      s->setSpecialValueText("自动");
    form.addRow(name, s);
    return s;
  };
  auto cpu = spin("CPU 目标 (%)", 10, 100), mem = spin("内存目标 (%)", 30, 95),
       jobs = spin("最大并行任务数", 1, 4),
       reserve =
           spin("保留逻辑处理器", 0, qMax(1, QThread::idealThreadCount() - 1)),
       filter = spin("滤波相位计算线程", 0, 12),
       unwrap = spin("解缠并行数", 0, 4),
       geo = spin("ALOS 地理编码线程", 0, 12);
  reserve->setSpecialValueText("");
  QLineEdit path;
  QPushButton browse("浏览");
  form.addRow(&path, &browse);
  QObject::connect(&browse, &QPushButton::clicked, &d, [&] {
    auto s = QFileDialog::getExistingDirectory(&d, "缓存目录", path.text());
    if (!s.isEmpty())
      path.setText(s);
  });
  form.addRow(&clean);
  form.addRow(&resume);
  form.addRow(&gpu);
  form.addRow(new QLabel(
      "新任务生效。自动调度至少保留一个求解进程，资源目标为软限制。"));
  auto load = [&] {
    multi.setChecked(p.multi);
    automatic.setChecked(p.automatic);
    clean.setChecked(p.clean);
    resume.setChecked(p.resume);
    gpu.setChecked(p.gpu);
    cpu->setValue(p.cpu);
    mem->setValue(p.mem);
    jobs->setValue(p.maxJobs);
    reserve->setValue(p.reserve);
    filter->setValue(p.filter);
    unwrap->setValue(p.unwrap);
    geo->setValue(p.geo);
    path.setText(p.path);
  };
  load();
  QDialogButtonBox buttons(QDialogButtonBox::RestoreDefaults |
                           QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  form.addRow(&buttons);
  QObject::connect(buttons.button(QDialogButtonBox::RestoreDefaults),
                   &QPushButton::clicked, &d, [&] {
                     p = Policy{};
                     load();
                   });
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, &d, [&] {
    p.path = QDir::fromNativeSeparators(path.text().trimmed());
    if (!QDir::isAbsolutePath(p.path) || !QDir().mkpath(p.path) ||
        !QFileInfo(p.path).isWritable()) {
      QMessageBox::warning(&d, "缓存", "请指定可写的绝对路径");
      return;
    }
    p.multi = multi.isChecked();
    p.automatic = automatic.isChecked();
    p.clean = clean.isChecked();
    p.resume = resume.isChecked();
    p.gpu = gpu.isChecked();
    p.cpu = cpu->value();
    p.mem = mem->value();
    p.maxJobs = jobs->value();
    p.reserve = reserve->value();
    p.filter = filter->value();
    p.unwrap = unwrap->value();
    p.geo = geo->value();
    p.sync(true);
    QThreadPool::globalInstance()->setMaxThreadCount(p.budget());
    d.accept();
  });
  d.exec();
}
class Monitor : public QDialog {
public:
  std::shared_ptr<Live> job;
  Cpu cpu;
  QLabel title, summary, resources, legend;
  QTableWidget grid;
  QProgressBar bar;
  QPushButton back{"后台运行"}, pause{"暂停调度"}, stop{"取消任务"};
  QTimer timer;
  explicit Monitor(std::shared_ptr<Live> j) : job(j) {
    setWindowTitle("SNAPHU · 整景并行解缠");
    resize(580, 510);
    auto box = new QVBoxLayout(this);
    box->addWidget(&title);
    box->addWidget(&bar);
    box->addWidget(&grid);
    box->addWidget(&legend);
    box->addWidget(&summary);
    box->addWidget(&resources);
    auto line = new QHBoxLayout;
    box->addLayout(line);
    for (auto b : {&back, &pause, &stop}) {
      line->addWidget(b);
      b->setAutoDefault(false);
    }
    grid.setEditTriggers(QAbstractItemView::NoEditTriggers);
    grid.setSelectionMode(QAbstractItemView::NoSelection);
    grid.horizontalHeader()->setMinimumSectionSize(68);
    grid.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    connect(&back, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(&pause, &QPushButton::clicked, this, [this] {
      job->paused = !job->paused;
      pause.setText(job->paused ? "继续调度" : "暂停调度");
    });
    connect(&stop, &QPushButton::clicked, this, [this] {
      job->cancel = true;
      stop.setText("正在取消…");
      stop.setEnabled(false);
      pause.setEnabled(false);
    });
    connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
    timer.start(500);
    refresh();
  }
  void reject() override { showMinimized(); }
  void closeEvent(QCloseEvent *e) override {
    e->ignore();
    showMinimized();
  }
  void refresh() {
    auto &j = *job;
    if (j.finished) {
      timer.stop();
      hide();
      deleteLater();
      return;
    }
    QMutexLocker lock(&j.mutex);
    int nx = j.nx, ny = j.ny, n = j.cells.size();
    auto cells = j.cells, steps = j.steps;
    QString header = QString("%1 · %2    %3 × %4    分块 %5 × %6")
                         .arg(j.sensor, j.stage)
                         .arg(j.w)
                         .arg(j.h)
                         .arg(nx)
                         .arg(ny);
    lock.unlock();
    title.setText(header);
    bar.setValue(j.percent);
    QStringList names{"等待", "计算", "完成", "失败", "重试", "无数据", "复用"},
        colors{"#edf1f6", "#1861ba", "#14764e", "#c43030",
               "#ffd24a", "#323845", "#00766f"};
    if (grid.rowCount() != ny) {
      grid.setColumnCount(nx);
      grid.setRowCount(ny);
      for (int i = 0; i < nx; i++)
        grid.setHorizontalHeaderItem(i, new QTableWidgetItem(QString("C%1").arg(
                                            i + 1, 2, 10, QChar('0'))));
      for (int i = 0; i < ny; i++)
        grid.setVerticalHeaderItem(i, new QTableWidgetItem(QString("R%1").arg(
                                          i + 1, 2, 10, QChar('0'))));
      QString text;
      for (int k = 0; k < 7; k++)
        text += "<font color='" + colors[k] + "'>■</font> " + names[k] + "　";
      legend.setText(text);
    }
    int counts[7] = {};
    for (int i = 0; i < n; i++) {
      int k = cells[i];
      counts[k]++;
      auto item = grid.item(i / nx, i % nx);
      if (!item) {
        item = new QTableWidgetItem;
        grid.setItem(i / nx, i % nx, item);
        item->setTextAlignment(Qt::AlignCenter);
      }
      if (item->data(Qt::UserRole).toInt() == 1 + k * 100 + steps[i])
        continue;
      item->setData(Qt::UserRole, 1 + k * 100 + steps[i]);
      item->setBackground(QColor(colors[k]));
      item->setForeground(QColor(k == 0 || k == 4 ? "black" : "white"));
      item->setText(k == Running ? (steps[i] >= 70   ? "后处理"
                                    : steps[i] >= 20 ? "求解"
                                                     : "准备")
                                 : names[k]);
    }
    int active = counts[Running] + counts[Retry],
        done = counts[Done] + counts[Reused], left = counts[Waiting] + active;
    auto eta = counts[Done] && left && !j.paused
                   ? QString("约 %1 分钟")
                         .arg(j.clock.elapsed() / 60000. * left / counts[Done],
                              0, 'f', 1)
                   : QString("—");
    summary.setText(QString("完成 %1 / %2（复用 %3）   运行 %4   等待 %5   "
                            "失败 %6   无数据 %7\n调度目标 %8    分块剩余 %9")
                        .arg(done)
                        .arg(n)
                        .arg(counts[Reused])
                        .arg(active)
                        .arg(counts[Waiting])
                        .arg(counts[Failed])
                        .arg(counts[Empty])
                        .arg(j.target.load())
                        .arg(eta));
    auto usage = cpu.sample();
    resources.setText(
        "CPU " +
        (usage < 0 ? QString("采样中") : QString::number(usage) + "%") + "   " +
        ram());
  }
};
} // namespace compute
