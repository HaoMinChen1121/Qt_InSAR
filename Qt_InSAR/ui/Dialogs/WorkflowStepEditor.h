#pragma once
#include "domain/params/ProcessingParameters.h"
#include "services/Unified/Request.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <functional>

namespace pipeline7 {
inline bool editStep(QWidget *owner, Request &j, bool allowLink) {
  QDialog d(owner);
  d.setWindowTitle("处理步骤");
  d.resize(650, 420);
  QFormLayout f(&d);
  QComboBox op, pol;
  for (auto it = registry().cbegin(); it != registry().cend(); ++it)
    op.addItem(it.key().section('/', 0, 0) + "  ·  " + it.value().title,
               it.key());
  op.setCurrentIndex(qMax(0, op.findData(j.key)));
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
                                      {"mcf", "使用 MCF 初始化"},
                                      {"diagnostics", "保留诊断栅格"},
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
                                      {"qualityBands", "生成含质量层的地图 QSAR（供 LOS）"},
                                      {"grade", "最低可靠等级"},
                                      {"prefix", "输出文件名前缀"},
                                      {"swaths", "子条带（留空为全部）"},
                                      {"gridMode", "目标格网"},
                                      {"epsg", "手动投影 EPSG"},
                                      {"gridReference", "ASF 参考格网"},
                                      {"flatEarth", "去平地"},
                                      {"phaseAlign", "相位对齐（适用时）"},
                                      {"azimuthRamp", "方位斜坡校正（适用时）"},
                                      {"visualization", "生成彩色图"},
                                      {"legacyPerIw", "保留逐 IW 输出（适用时）"},
                                      {"prefilter", "预滤波"},
                                      {"center", "使用中心窗口"},
                                      {"seed", "手动偏移（列 行）"},
                                      {"looksRoi", "独立视数估计区"},
                                      {"saveComplex", "保存复数滤波结果"},
                                      {"snaphu", "使用 SNAPHU（取消为质量引导）"},
                                      {"mask", "外部掩膜"},
                                      {"concentration", "质量引导集中度阈值"},
                                      {"reference", "参考方式或参考区"},
                                      {"referenceMode", "参考基准"},
                                      {"areas", "多矩形参考区"},
                                      {"coherenceFile", "自动基准相干性"},
                                      {"limit", "色限 ± mm（0 自动）"},
                                      {"delayFile", "差分偏差（mm）"},
                                      {"asfPhase", "ASF 解缠相位"},
                                      {"asfLos", "ASF LOS"}};
  QMap<QString, std::function<QJsonValue()>> values;
  auto update = [&](bool changed) {
    auto key = op.currentData().toString();
    auto spec = registry().value(key);
    auto selected = changed ? pol.currentText() : j.pol;
    pol.clear();
    pol.addItems(channelsFor(key));
    // A previous channel may not exist on the new input. Require explicit selection.
    if (!selected.isEmpty()) pol.setCurrentIndex(pol.findText(selected));
    other->setEnabled(spec.pair);
    out->setEnabled(key != "S1/geocode");
    const auto defaults = parameters::defaultsFor(key);
    QString msg = "单步可独立运行。输入 $prev 引用上一行成功生成的成果。";
    if (key == "S1/geocode")
      msg = "输出沿用源产品所在目录。";
    if (key == "ALOS1/register_ifg")
      msg = "默认整景。指定选区或中心窗口二选一。手动偏移留空使用自动配准，负偏移可用。";
    if (key == "NISAR/unwrap")
      msg = "可选解缠窗口相对于滤波产品，留空为整景。";
    if (key == "NISAR/filter")
      msg = "RIFG 只接受线极化。选区按列、行、宽、高填写，行列从 0 开始。";
    if (key == "NISAR/import")
      msg = "RUNW / GUNW 必须确认相位符号。RIFG 无需设置符号。";
    if (key == "S1/register" || key == "S1/ifg" || key == "S1/diff_ifg")
      msg = "按原服务处理共同极化。使用 DEM 前请在本机确认高程基准。";
    if (key.endsWith("/los"))
      msg = "手动参考填写选区。多矩形用英文分号分隔。自动选区需要相干性栅格。行列从 0 开始。";
    if (key == "NISAR/los")
      msg = "选择 RUNW 或 GUNW 并确认频组和符号。选区和参考方式二选一，支持 auto、all、cc 编号、点或多矩形。诊断 DEM 仅限 GUNW。";
    if (key == "ALOS1/geocode")
      msg = "请提供椭球高 DEM。若下一步为 LOS，请勾选生成含质量层的地图 QSAR。";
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
      } else if (k == "sign" || k == "frequency" || k == "grid" || k == "gridMode" || k == "referenceMode") {
        auto box = new QComboBox;
        if (k == "gridMode") {
          box->addItem("自动分带", QString("auto"));
          box->addItem("局部横轴墨卡托", QString("local"));
          box->addItem("手动投影 EPSG", QString("epsg"));
          box->addItem("继承 DEM 格网", QString("dem"));
          box->addItem("继承 ASF 格网", QString("asf"));
        } else if (k == "referenceMode") {
          for (auto label : QStringList{"点或矩形", "最大连通域", "多矩形并集", "高相干低离散区"})
            box->addItem(label, box->count());
        } else if (k == "grid") {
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
        field->setObjectName("option_" + k);
        if (parameters::fileOption(k)) {
          field->setText(v.toString());
          auto line = new QHBoxLayout;
          line->addWidget(field);
          auto pick = new QPushButton("选择");
          line->addWidget(pick);
          QObject::connect(pick, &QPushButton::clicked, &d, [field, &d] {
            auto path = QFileDialog::getOpenFileName(&d, "选择栅格文件");
            if (!path.isEmpty())
              field->setText(path);
          });
          form->addRow(labels[k], line);
        } else {
          if (k == "prefix" || k == "reference") {
            field->setText(v.toString());
            field->setPlaceholderText(k=="prefix" ? "留空使用原默认值" : "auto / all / cc 1 / 120 80");
          } else if (k == "areas") {
            QStringList boxes;
            for (auto rect : v.toArray()) boxes << parameters::referenceText({{"roi",rect}});
            field->setText(boxes.join("; "));
            field->setPlaceholderText("0 0 32 32; 60 60 32 32");
          } else if (k == "roi" || k == "looksRoi" || k == "seed" || k == "swaths") {
            QStringList parts;
            for (auto x : v.toArray())
              parts << (x.isString() ? x.toString() : QString::number(x.toInt()));
            field->setText(parts.join(" "));
            field->setPlaceholderText(k=="seed" ? "-5 12" : k=="swaths" ? "IW1 IW2" : "列 行 宽 高");
          } else if (v.isDouble())
            field->setText(QString::number(v.toDouble(), 'g',
                                           QLocale::FloatingPointShortest));
          form->addRow(labels[k], field);
        }
        values[k] = [field, k]() -> QJsonValue {
          auto s = field->text().trimmed();
          if (s.isEmpty())
            return QJsonValue::Undefined;
          if (parameters::fileOption(k) || k == "prefix" || k == "reference")
            return s;
          if (k == "swaths") return QJsonArray::fromStringList(s.simplified().toUpper().split(' '));
          if (k == "areas") {
            QJsonArray boxes;
            for (auto group : s.split(';')) {
              QJsonArray rect;
              for (auto item : group.simplified().split(' ')) {
                bool parsed = false;
                rect.append(item.toInt(&parsed));
                check(parsed, "多矩形请输入整数，用英文分号分隔");
              }
              boxes.append(rect);
            }
            return boxes;
          }
          bool ok = false;
          if (k == "roi" || k == "looksRoi" || k == "seed") {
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
} // namespace pipeline7
