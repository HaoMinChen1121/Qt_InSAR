#include "ui/Dialogs/WorkflowStepEditor.h"
#include "domain/params/ProcessingParameters.h"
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
            registry().value(jobs[i].key).pair ? "保持主景不变，选择一组辅景或配准结果" :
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
