#include "ui/Dialogs/WorkflowPanel.h"
#include "core/Utilities/Version.h"
#include "workflow/Plan.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QTableWidget>
#include <QtConcurrent/QtConcurrentRun>
#include <memory>

namespace pipeline7 {
namespace {
QString compact(QJsonObject obj) {
  return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}
QString inputLabel(QString path) {
  return path == "$prev" ? QString("上一步成果") : QFileInfo(path).fileName();
}
bool editStep(QWidget *owner, Request &j, bool allowLink) {
  QDialog d(owner);
  d.setWindowTitle("处理步骤");
  d.resize(650, 420);
  QFormLayout f(&d);
  QComboBox op, pol;
  for (auto it = registry().cbegin(); it != registry().cend(); ++it)
    op.addItem(it.key().section('/', 0, 0) + "  ·  " + it.value().title,
               it.key());
  op.setCurrentIndex(qMax(0, op.findData(j.key)));
  pol.addItems({"VV", "VH", "HH", "HV"});
  pol.setCurrentText(j.pol);
  f.addRow("卫星与操作", &op);
  f.addRow("极化", &pol);
  QLineEdit first(j.input), second(j.secondary), dest(j.output);
  auto row = [&](QString label, QLineEdit *box, bool folder) {
    auto layout = new QHBoxLayout;
    layout->addWidget(box);
    auto browse = new QPushButton("选择");
    layout->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, &d, [&, box, folder] {
      QString file =
          folder
              ? QFileDialog::getExistingDirectory(&d, "输出目录", box->text())
              : QFileDialog::getOpenFileName(&d, "选择产品", box->text());
      if (!file.isEmpty())
        box->setText(file);
    });
    if (allowLink && !folder) {
      auto prev = new QPushButton("上一步");
      layout->addWidget(prev);
      QObject::connect(prev, &QPushButton::clicked, &d,
                       [box] { box->setText("$prev"); });
    }
    auto group = new QWidget;
    layout->setContentsMargins(0, 0, 0, 0);
    group->setLayout(layout);
    f.addRow(label, group);
    return group;
  };
  row("输入 / 主景", &first, false);
  auto other = row("辅景 / 配准结果", &second, false);
  auto out = row("输出根目录", &dest, true);
  QLabel hint;
  hint.setWordWrap(true);
  hint.setTextFormat(Qt::PlainText);
  QScrollArea scroll;
  scroll.setWidgetResizable(true);
  scroll.setMinimumHeight(220);
  f.addRow(&scroll);
  f.addRow(&hint);
  const QMap<QString, QString> labels{{"range", "距离向多视"},
                                      {"azimuth", "方位向多视"},
                                      {"roi", "选区（列 行 宽 高）"},
                                      {"height", "参考椭球高（米）"},
                                      {"radius", "搜索半径（像元）"},
                                      {"dem", "DEM"},
                                      {"geoid", "起伏格网（可选）"},
                                      {"alpha", "Goldstein 强度"},
                                      {"threshold", "相干阈值"},
                                      {"window", "FFT 窗口"},
                                      {"looks", "有效视数"},
                                      {"autoLooks", "试验性视数估算"},
                                      {"minArea", "连通域最小面积"},
                                      {"maxRegions", "每块最大域数"},
                                      {"tile", "分块边长（空为自动）"},
                                      {"workers", "最大并行数"},
                                      {"halo", "单侧重叠"},
                                      {"cost", "可靠域代价阈值"},
                                      {"power", "双景功率归一化"},
                                      {"multi", "双尺度融合"},
                                      {"slope", "条纹趋势补偿"},
                                      {"adaptive", "自适应滤波"},
                                      {"grid", "多视格网"},
                                      {"frequency", "频组"},
                                      {"sign", "相位转 LOS"},
                                      {"amplitude", "采用复数振幅"},
                                      {"interpolate", "同域双线性插值"},
                                      {"grade", "最低可靠等级"}};
  QMap<QString, std::function<QJsonValue()>> values;
  auto update = [&](bool changed) {
    auto key = op.currentData().toString();
    auto spec = registry().value(key);
    other->setEnabled(spec.pair);
    out->setEnabled(key != "S1/geocode");
    bool alos = key.startsWith("ALOS1/");
    QJsonObject defaults{{"range", alos ? 1 : 20},
                         {"azimuth", alos ? 5 : 4},
                         {"height", 1500},
                         {"radius", 48},
                         {"alpha", .6},
                         {"threshold", .30},
                         {"window", 32},
                         {"looks", alos ? 10. : 23.8},
                         {"autoLooks", false},
                         {"minArea", 100},
                         {"maxRegions", 4096},
                         {"workers", 16},
                         {"halo", 128},
                         {"cost", 300},
                         {"power", true},
                         {"multi", true},
                         {"slope", true},
                         {"adaptive", true},
                         {"grid", 0},
                         {"amplitude", false},
                         {"interpolate", false},
                         {"grade", 2}};
    QString msg = "单步可独立运行。输入 $prev 引用上一行成功生成的成果。";
    if (key == "S1/geocode")
      msg = "输出沿用源产品所在目录。";
    if (key == "ALOS1/register_ifg")
      msg = "省略选区将处理整景，行列从 0 开始。";
    if (key == "NISAR/import")
      msg = "RUNW / GUNW 必须确认相位符号。RIFG 无需设置符号。";
    if (key == "S1/register" || key == "S1/ifg" || key == "S1/diff_ifg")
      msg = "按原服务处理共同极化。使用 DEM 前请在本机确认高程基准。";
    if (key == "S1/los" || key == "NISAR/filter")
      msg = "必须填写选区，行列从 0 开始。LOS 采用该参考区中位数。";
    if (key == "ALOS1/geocode")
      msg = "请提供已转换为椭球高的 DEM。";
    hint.setText(msg);
    values.clear();
    auto content = new QWidget;
    auto form = new QFormLayout(content);
    for (auto k : spec.options) {
      auto v = !changed && j.options.contains(k) ? j.options.value(k)
                                                 : defaults.value(k);
      if (v.isBool()) {
        auto checkBox = new QCheckBox;
        checkBox->setChecked(v.toBool());
        form->addRow(labels[k], checkBox);
        values[k] = [checkBox] { return QJsonValue(checkBox->isChecked()); };
      } else if (k == "sign" || k == "frequency" || k == "grid") {
        auto box = new QComboBox;
        if (k == "grid") {
          for (auto item :
               QStringList{"继承干涉图", "1 × 1", "1 × 5", "2 × 10"})
            box->addItem(item, box->count());
        } else if (k == "sign") {
          box->addItem("未指定");
          box->addItem("+λ / 4π", 1);
          box->addItem("−λ / 4π", -1);
        } else {
          box->addItem("请选择");
          box->addItem("A", QString("A"));
          box->addItem("B", QString("B"));
        }
        box->setCurrentIndex(qMax(0, box->findData(v.toVariant())));
        form->addRow(labels[k], box);
        values[k] = [box] {
          return box->currentData().isValid()
                     ? QJsonValue::fromVariant(box->currentData())
                     : QJsonValue(QJsonValue::Undefined);
        };
      } else {
        auto field = new QLineEdit;
        if (k == "dem" || k == "geoid") {
          field->setText(v.toString());
          auto line = new QHBoxLayout;
          line->addWidget(field);
          auto pick = new QPushButton("选择");
          line->addWidget(pick);
          QObject::connect(pick, &QPushButton::clicked, &d, [field, &d] {
            auto path = QFileDialog::getOpenFileName(&d, "选择高程文件");
            if (!path.isEmpty())
              field->setText(path);
          });
          form->addRow(labels[k], line);
        } else {
          if (k == "roi") {
            QStringList parts;
            for (auto x : v.toArray())
              parts << QString::number(x.toInt());
            field->setText(parts.join(" "));
            field->setPlaceholderText("例如 0 0 1024 1024");
          } else if (v.isDouble())
            field->setText(QString::number(v.toDouble(), 'g',
                                           QLocale::FloatingPointShortest));
          form->addRow(labels[k], field);
        }
        values[k] = [field, k]() -> QJsonValue {
          auto s = field->text().trimmed();
          if (s.isEmpty())
            return QJsonValue::Undefined;
          if (k == "dem" || k == "geoid")
            return s;
          bool ok = false;
          if (k == "roi") {
            QJsonArray a;
            for (auto item : s.simplified().split(' ')) {
              int x = item.toInt(&ok);
              check(ok, "选区必须为整数");
              a.append(x);
            }
            return a;
          }
          double x = s.toDouble(&ok);
          check(ok, "数值输入无效 " + k);
          return x;
        };
      }
    }
    if (spec.options.isEmpty())
      form->addRow(new QLabel("使用原生数据读取器，保留全部可用极化。"));
    scroll.setWidget(content);
  };
  update(false);
  QObject::connect(&op, QOverload<int>::of(&QComboBox::currentIndexChanged), &d,
                   [&] { update(true); });
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  f.addRow(&buttons);
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, &d, [&] {
    try {
      QJsonObject params;
      for (auto it = values.cbegin(); it != values.cend(); ++it)
        params.insert(it.key(), it.value()());
      Request req{op.currentData().toString(),
                  first.text().trimmed(),
                  other->isEnabled() ? second.text().trimmed() : QString(),
                  out->isEnabled() ? dest.text().trimmed() : QString(),
                  pol.currentText(),
                  params};
      req.validate(allowLink);
      j = req;
      d.accept();
    } catch (const std::exception &e) {
      QMessageBox::warning(&d, "检查步骤", QString::fromUtf8(e.what()));
    }
  });
  return d.exec() == QDialog::Accepted;
}
class Panel final : public QDialog {
  QVector<Request> jobs;
  QJsonArray results;
  QTableWidget *table;
  QLabel *status;
  QProgressBar *bar;
  QPushButton *pause, *cancel, *start, *exportBtn;
  QWidget *edit;
  std::shared_ptr<Control> ctl;
  QFutureWatcher<QJsonArray> *watch;
  void redraw() {
    results = QJsonArray();
    exportBtn->setEnabled(false);
    table->setRowCount(jobs.size());
    bar->setValue(0);
    for (int i = 0; i < jobs.size(); i++) {
      auto j = jobs[i];
      int col = 0;
      for (QString s : QStringList{j.sensor(), registry().value(j.key).title,
                                   j.pol, inputLabel(j.input), "等待", ""}) {
        auto item = new QTableWidgetItem(s);
        item->setToolTip(compact(j.json()));
        table->setItem(i, col++, item);
      }
    }
    status->setText(
        QString("共 %1 "
                "步。引用上一步会按顺序执行，独立输入可在前一任务失败后继续。")
            .arg(jobs.size()));
  }
  void toggle(bool busy) {
    edit->setEnabled(!busy);
    start->setEnabled(!busy);
    pause->setEnabled(busy);
    cancel->setEnabled(busy);
    pause->setText("暂停派发");
    exportBtn->setEnabled(!busy && !results.isEmpty());
  }
  void save(bool report) {
    QString path = QFileDialog::getSaveFileName(
        this, report ? "导出执行记录" : "保存工作流",
        report ? "run.json" : "plan.json", "JSON (*.json)");
    if (path.isEmpty())
      return;
    QJsonArray steps;
    for (auto j : jobs)
      steps.append(j.json());
    QJsonObject doc{{"format", report ? "InSAR-Run-1" : "InSAR-Plan-1"},
                    {"version", INSAR_VERSION},
                    {"steps", steps}};
    if (report)
      doc["results"] = results;
    QSaveFile file(path);
    auto data = QJsonDocument(doc).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() ||
        !file.commit())
      QMessageBox::warning(this, "保存失败", file.errorString());
  }
  void launch() {
    try {
      check(!jobs.isEmpty(), "请先添加处理步骤");
      for (int i = 0; i < jobs.size(); ++i)
        jobs[i].validate(i > 0);
    } catch (const std::exception &e) {
      QMessageBox::warning(this, "任务检查", QString::fromUtf8(e.what()));
      return;
    }
    redraw();
    ctl = std::make_shared<Control>();
    toggle(true);
    auto notify = [this, token = ctl](int i, QJsonObject event) {
      QMetaObject::invokeMethod(
          this,
          [this, i, event, token] {
            if (ctl != token)
              return;
            auto msg = event["error"].toString(
                event["path"].toString(event["message"].toString()));
            table->item(i, 4)->setText(event["state"].toString());
            table->item(i, 5)->setText(msg);
            table->item(i, 5)->setToolTip(msg);
            bar->setValue(
                (100 * i + qBound(0, event["percent"].toInt(100), 100)) /
                jobs.size());
          },
          Qt::QueuedConnection);
    };
    watch->setFuture(QtConcurrent::run([data = jobs, token = ctl, notify] {
      return run(data, *token, execute, notify);
    }));
  }

public:
  explicit Panel(QWidget *owner) : QDialog(owner) {
    setObjectName("insarWorkflow7");
    resize(1000, 510);
    setWindowModality(Qt::WindowModal);
    auto layout = new QVBoxLayout(this);
    edit = new QWidget;
    auto tools = new QHBoxLayout(edit);
    tools->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(edit);
    auto button = [&](QHBoxLayout *l, QString title, auto fn) {
      auto b = new QPushButton(title);
      l->addWidget(b);
      b->setAutoDefault(false);
      connect(b, &QPushButton::clicked, this, fn);
      return b;
    };
    button(tools, "添加步骤", [this] { add(); });
    button(tools, "编辑", [this] { modify(); });
    auto appendInputs = [this](bool chain) {
      int i = table->currentRow();
      try {
        expandInputs(jobs,i,{},chain);
        auto files = QFileDialog::getOpenFileNames(this,
            chain ? "按首行和后续依赖步骤追加整组任务" : "沿用选中步骤的参数，追加独立输入");
        if (files.isEmpty()) return;
        jobs += expandInputs(jobs,i,files,chain);
        redraw();
      } catch(const std::exception &e) {
        QMessageBox::warning(this,"批量添加",QString::fromUtf8(e.what()));
      }
    };
    button(tools, "批量添加输入", [appendInputs]{appendInputs(false);});
    button(tools, "批量复制流程", [appendInputs]{appendInputs(true);});
    button(tools, "移除", [this] {
      int i = table->currentRow();
      if (i < 0)
        return;
      if (i + 1 < jobs.size() &&
          dependsOnPrevious(jobs[i+1])) {
        QMessageBox::information(this, "步骤依赖",
                                 "请先修改或移除依赖此步骤的下一行");
        return;
      }
      jobs.removeAt(i);
      redraw();
    });
    button(tools, "清空", [this] {
      if (QMessageBox::question(this, "清空", "清空任务列表？已有成果保留。") ==
          QMessageBox::Yes) {
        jobs.clear();
        redraw();
      }
    });
    tools->addStretch();
    button(tools, "导入计划", [this] { load(); });
    button(tools, "保存计划", [this] { save(false); });
    table = new QTableWidget(0, 6);
    table->setHorizontalHeaderLabels(
        {"卫星", "处理阶段", "极化", "输入", "状态", "成果路径 / 诊断"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setColumnWidth(1, 175);
    table->setColumnWidth(2, 60);
    table->setColumnWidth(3, 180);
    connect(table, &QTableWidget::cellDoubleClicked, this,
            [this](int i, int col) {
              if (col == 5)
                QApplication::clipboard()->setText(table->item(i, col)->text());
              else if (!ctl)
                modify();
            });
    layout->addWidget(table);
    status = new QLabel;
    status->setWordWrap(true);
    layout->addWidget(status);
    bar = new QProgressBar;
    layout->addWidget(bar);
    auto bottom = new QHBoxLayout;
    layout->addLayout(bottom);
    exportBtn = button(bottom, "导出执行记录", [this] { save(true); });
    bottom->addStretch();
    pause = button(bottom, "暂停派发", [this] {
      ctl->paused = !ctl->paused;
      pause->setText(ctl->paused ? "继续派发" : "暂停派发");
    });
    cancel = button(bottom, "取消", [this] {
      ctl->stop = true;
      pause->setEnabled(false);
      status->setText("已请求取消，等待当前服务安全退出");
    });
    start = button(bottom, "运行全部", [this] { launch(); });
    watch = new QFutureWatcher<QJsonArray>(this);
    connect(watch, &QFutureWatcherBase::finished, this, [this] {
      int ok = 0;
      try {
        results = watch->result();
        for (auto item : results)
          if (item.toObject()["state"] == "完成")
            ok++;
        status->setText(
            QString("完成 %1 / %2 步。双击末列可复制路径或错误信息。")
                .arg(ok)
                .arg(jobs.size()));
      } catch (...) {
        status->setText("工作流出现未处理异常，请检查输出目录");
      }
      ctl.reset();
      toggle(false);
    });
    redraw();
    toggle(false);
  }
  void reject() override {
    if (!ctl)
      QDialog::reject();
    else
      status->setText("运行中，请先取消或等待结束");
  }
  ~Panel() override {
    if (ctl) {
      ctl->stop = true;
      watch->waitForFinished();
    }
  }
  void add() {
    if (ctl)
      return;
    Request j{"ALOS1/import", "", "", "", "HH", {}};
    if (!jobs.isEmpty()) {
      j.input = "$prev";
      j.pol = jobs.last().pol;
      j.output = jobs.last().output;
    }
    if (editStep(this, j, !jobs.isEmpty())) {
      jobs.append(j);
      redraw();
      table->selectRow(jobs.size() - 1);
    }
  }
  void modify() {
    int i = table->currentRow();
    if (i >= 0 && editStep(this, jobs[i], i > 0))
      redraw();
  }
  void load() {
    if (ctl)
      return;
    QFile f(
        QFileDialog::getOpenFileName(this, "追加工作流", {}, "JSON (*.json)"));
    if (f.fileName().isEmpty())
      return;
    try {
      check(f.open(QIODevice::ReadOnly) && f.size() <= 4194304,
            "文件不可读或超过 4 MiB");
      auto obj = QJsonDocument::fromJson(f.readAll()).object();
      auto steps = obj["steps"].toArray();
      check(obj["format"] == "InSAR-Plan-1" && !steps.isEmpty() &&
                steps.size() <= 4096,
            "请选择有效的 InSAR-Plan-1 工作流");
      QVector<Request> extra;
      for (auto v : steps) {
        auto j = Request::parse(v.toObject());
        j.validate(!extra.isEmpty());
        extra.append(j);
      }
      jobs += extra;
      redraw();
    } catch (const std::exception &e) {
      QMessageBox::warning(this, "导入失败", QString::fromUtf8(e.what()));
    }
  }
};
} // namespace
void showPlan(QWidget *owner, bool batch, bool add, bool load) {
  auto win = static_cast<Panel *>(owner->findChild<QDialog *>(
      "insarWorkflow7", Qt::FindDirectChildrenOnly));
  if (!win)
    win = new Panel(owner);
  win->setWindowTitle(batch ? "批处理 · 任务队列" : "工作流 · 处理步骤");
  win->show();
  win->raise();
  if (add)
    win->add();
  else if (load)
    win->load();
}
} // namespace pipeline7
