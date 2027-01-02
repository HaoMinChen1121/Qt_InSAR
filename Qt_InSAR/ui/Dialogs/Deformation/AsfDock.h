#pragma once
#include "ui/Ribbon/IconManager.h"
#include "ui/Dialogs/Deformation/AsfView.h"
#include "ui/Dialogs/Deformation/PointDock.h"
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QtConcurrent/QtConcurrentRun>
namespace losprobe {
class PatchModel : public QAbstractTableModel {
  public:
    std::shared_ptr<asf::Result> result;
    QVector<int> ids;
    int rowCount(const QModelIndex & = {}) const override { return ids.size(); }
    int columnCount(const QModelIndex & = {}) const override { return asf::fields().size(); }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole)
            return {};
        return orientation == Qt::Horizontal ? asf::fields().value(section) : num(section + 1);
    }
    QVariant data(const QModelIndex &idx, int role) const override {
        if (!idx.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
            return {};
        auto text = asf::row(*result, result->patches[ids[idx.row()]])[idx.column()];
        if (role == Qt::ToolTipRole || text.isEmpty())
            return text;
        int j = idx.column();
        if (j < 2 || j == 8 || j == 11 || j >= 14)
            return text;
        return QString::number(text.toDouble(), 'f', j == 3 || j == 4 ? 6 : 4);
    }
    int minCount = 1, maxEdge = 0, sortKey = 7;
    double minPeak = 0;
    QString search;
    Qt::SortOrder order = Qt::DescendingOrder;
    void sort(int k, Qt::SortOrder o) override {
        if (k < 0 || k >= columnCount())
            return;
        sortKey = k;
        order = o;
        beginResetModel();
        sortRows();
        endResetModel();
    }
    void sortRows() {
        if (!result)
            return;
        QVector<double> keys(result->patches.size());
        for (int i : ids) {
            auto t = asf::row(*result, result->patches[i])[sortKey];
            keys[i] = t.isEmpty() ? NAN : t.toDouble();
        }
        std::stable_sort(ids.begin(), ids.end(), [&](int x, int y) {
            if (!std::isfinite(keys[x]))
                return false;
            if (!std::isfinite(keys[y]))
                return true;
            return order == Qt::AscendingOrder ? keys[x] < keys[y] : keys[x] > keys[y];
        });
    }
    void reload(std::shared_ptr<asf::Result> r, bool only) {
        beginResetModel();
        result = r;
        ids.clear();
        if (r)
            for (int i = 0; i < r->patches.size(); i++)
                if ((!only || r->patches[i].cycle) && r->patches[i].count >= minCount &&
                    r->patches[i].peak >= minPeak && (!maxEdge || r->patches[i].edge <= maxEdge) &&
                    (search.isEmpty() || num(r->patches[i].id) == search))
                    ids << i;
        sortRows();
        endResetModel();
    }
};
class AsfDock : public QDockWidget {
  public: void cancelForExit(){if(flag)flag->store(true);}
  private:
    Dock *points;
    QgsMapCanvas *canvas;
    asf::View *view = new asf::View;
    PatchModel *model = new PatchModel;
    QTableView *table = new QTableView;
    QLabel *status = new QLabel, *detail = new QLabel;
    QCheckBox *only = new QCheckBox("仅候选");
    QComboBox *mode = new QComboBox;
    std::shared_ptr<std::atomic_bool> flag;
    std::function<void(QString)> load;
    QgsRubberBand *outline = nullptr;
    void locate(int row) {
        if (row < 0 || row >= model->ids.size())
            return;
        auto r = view->data;
        int idx = model->ids[row];
        if (view->mode >= 5)
            mode->setCurrentIndex(4);
        view->focusPatch(idx);
        auto &p = r->patches[idx];
        double x, y;
        GDALApplyGeoTransform(r->gt, p.peakPixel % r->w + .5, p.peakPixel / r->w + .5, &x, &y);
        try {
            QgsCoordinateTransform tr(QgsCoordinateReferenceSystem::fromWkt(r->wkt),
                                      canvas->mapSettings().destinationCrs(), QgsProject::instance());
            double size = std::sqrt(r->area) * 1000 * qMax(30, 2 * qMax(p.rect.width(), p.rect.height()));
            auto bounds = tr.transformBoundingBox(QgsRectangle(x - size, y - size, x + size, y + size));
            QgsMultiPolylineXY edges;
            auto vertex = [&](int col, int line) {
                double e, n;
                GDALApplyGeoTransform(r->gt, col, line, &e, &n);
                return tr.transform(QgsPointXY(e, n));
            };
            for (int j = p.rect.top(); j <= p.rect.bottom(); ++j)
                for (int i = p.rect.left(); i <= p.rect.right(); ++i) {
                    int k = j * r->w + i;
                    if (r->labels[k] != p.id)
                        continue;
                    if (!i || r->labels[k - 1] != p.id)
                        edges << QgsPolylineXY{vertex(i, j), vertex(i, j + 1)};
                    if (!j || r->labels[k - r->w] != p.id)
                        edges << QgsPolylineXY{vertex(i, j), vertex(i + 1, j)};
                    if (i + 1 == r->w || r->labels[k + 1] != p.id)
                        edges << QgsPolylineXY{vertex(i + 1, j), vertex(i + 1, j + 1)};
                    if (j + 1 == r->h || r->labels[k + r->w] != p.id)
                        edges << QgsPolylineXY{vertex(i, j + 1), vertex(i + 1, j + 1)};
                }
            outline->setToGeometry(QgsGeometry::fromMultiPolylineXY(edges),
                                   canvas->mapSettings().destinationCrs());
            canvas->setExtent(bounds);
            canvas->refresh();
            detail->setText(QString("#%1   峰值行列 (1 基) %2, %3   周期 %4 mm   %5")
                                .arg(p.id)
                                .arg(p.peakPixel / r->w + 1)
                                .arg(p.peakPixel % r->w + 1)
                                .arg(r->period)
                                .arg(p.cycle ? "疑似整数周，需复核" : "未达到候选标准"));
        } catch (const QgsCsException &) {
            detail->setText("地图坐标转换失败");
        }
    }
    void begin() {
        if (flag)
            return;
        asf::Config c;
        try {
            c.dir = points->active().absolutePath();
            Product p(QDir(c.dir), true);
        } catch (const std::exception &e) {
            QMessageBox::warning(this, "ASF", QString::fromUtf8(e.what()));
            return;
        }
        QDialog dlg(this);
        dlg.setWindowTitle("ASF 差异空间诊断");
        dlg.resize(690, 350);
        auto form = new QFormLayout(&dlg);
        form->addRow(new QLabel("本地  " + c.dir));
        auto path = [&](QString label, QString def, bool folder = false) {
            auto row = new QHBoxLayout;
            auto edit = new QLineEdit(def);
            row->addWidget(edit);
            auto b = new QPushButton("…");
            row->addWidget(b);
            connect(b, &QPushButton::clicked, &dlg, [edit, folder, &dlg] {
                auto f = folder ? QFileDialog::getExistingDirectory(&dlg, "输出目录", edit->text())
                                : QFileDialog::getOpenFileName(&dlg, "带空间定位的单波段栅格", edit->text(),
                                                               "GeoTIFF (*.tif *.tiff)");
                if (!f.isEmpty())
                    edit->setText(f);
            });
            form->addRow(label, row);
            return edit;
        };
        auto qa = stage::read(QDir(c.dir).filePath("displacement_quality.json"));
        auto src = qa["localMinusASF"].toObject()["asfLosM"].toString();
        auto input = path("ASF LOS (m)", QFileInfo(src).isFile() ? src : ""), dem = path("可选 DEM (m)", {}),
             coh = path("可选相干性 (0–1)", {}),
             out = path("输出父目录", QFileInfo(c.dir).absolutePath(), true);
        auto spin = [&](QString name, double v) {
            auto s = new QDoubleSpinBox;
            s->setRange(.001, 10000);
            s->setDecimals(3);
            s->setValue(v);
            form->addRow(name, s);
            return s;
        };
        auto threshold = spin("绝对差 > mm", 2), tol = spin("整数周容差 ±mm", 1);
        auto minimum = new QSpinBox;
        minimum->setRange(1, 10000000);
        minimum->setValue(3);
        form->addRow("候选最少像元 (支持率 ≥80%)", minimum);
        auto confirm = new QCheckBox("已核实 ASF 原始 LOS 为米、早至晚、朝向卫星为正");
        form->addRow(new QLabel("外部栅格按本地 LOS 网格最近邻对齐；共同有效参考像元分别取中位数归零。"));
        form->addRow(confirm);
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
            if (!confirm->isChecked() || !QFileInfo(input->text()).isFile() ||
                !QFileInfo(out->text()).isDir()) {
                QMessageBox::warning(&dlg, "检查输入", "请选择 ASF 文件、输出目录并确认观测约定");
                return;
            }
            dlg.accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted)
            return;
        c.input = input->text();
        c.out = out->text();
        c.dem = dem->text();
        c.coh = coh->text();
        c.threshold = threshold->value();
        c.tolerance = tol->value();
        c.minimum = minimum->value();
        auto stop = std::make_shared<std::atomic_bool>(false);
        flag = stop;
        status->setText("计算中，完成后更新视图…");
        auto watcher = new QFutureWatcher<std::shared_ptr<asf::Result>>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            auto r = watcher->result();
            watcher->deleteLater();
            flag.reset();
            pending.clear();
            if (!r->error.isEmpty()) {
                status->setText("本次未完成，保留上次结果");
                QMessageBox::warning(this, "ASF", r->error);
                return;
            }
            applyResult(r);
            if (isVisible())
                load(r->path + "/asfdiagnostic.qsar");
        });
        watcher->setFuture(QtConcurrent::run([c, stop] {
            auto r = std::make_shared<asf::Result>();
            r->cfg = c;
            try {
                asf::run(*r, *stop);
            } catch (const std::exception &e) {
                r->error = QString::fromUtf8(e.what());
            }
            return r;
        }));
    }

  public:
    std::function<void(bool)> settings;
    void applyResult(std::shared_ptr<asf::Result> r) {
        outline->reset(Qgis::GeometryType::Line);
        if (view->data)
            settings(true);
        view->setResult(r);
        only->setChecked(false);
        model->reload(r, false);
        settings(false);
        auto q = r->report;
        status->setText(QString("配对 %1   参考 %2   Bias %3   MAE %4   RMSE %5   |差| P95 %6 mm   "
                                "超阈值 %7   斑块 %8   候选 %9")
                            .arg(q["paired"].toInt())
                            .arg(q["commonReferencePixels"].toInt())
                            .arg(q["biasMm"].toDouble(), 0, 'f', 4)
                            .arg(q["maeMm"].toDouble(), 0, 'f', 4)
                            .arg(q["rmseMm"].toDouble(), 0, 'f', 4)
                            .arg(q["p95AbsMm"].toDouble(), 0, 'f', 4)
                            .arg(q["anomalies"].toInt())
                            .arg(r->patches.size())
                            .arg(q["candidates"].toInt()));
        detail->setText(r->path);
        status->setToolTip(r->path);

        if (refresh)
            refresh(r->path, r->report);
    }
    std::function<void(QString, QJsonObject)> refresh;
    QString pending;
    void reopen(QString path) {
        if (flag) {
            pending = path;
            return;
        }
        if (view->data && QDir(view->data->path) == QDir(path)) {
            if (refresh)
                refresh(path, view->data->report);
            show();
            raise();
            return;
        }
        flag = std::make_shared<std::atomic_bool>(false);
        auto w = new QFutureWatcher<std::shared_ptr<asf::Result>>(this);
        show();
        raise();
        status->setText("正在恢复诊断…");
        connect(w, &QFutureWatcherBase::finished, this, [this, w] {
            auto r = w->result();
            w->deleteLater();
            bool stopped = flag->load();
            flag.reset();
            if (!pending.isEmpty()) {
                auto path = pending;
                pending.clear();
                reopen(path);
                return;
            }
            if (stopped || !r->error.isEmpty()) {
                status->setText(stopped ? "已取消恢复" : "未恢复，保留上一结果：" + r->error);
                return;
            }
            applyResult(r);
        });
        w->setFuture(QtConcurrent::run([path] {
            auto r = std::make_shared<asf::Result>();
            try {
                asf::restore(*r, path);
            } catch (const std::exception &e) {
                r->error = QString::fromUtf8(e.what());
            }
            return r;
        }));
    }
    AsfDock(Dock *d, QgsMapCanvas *m, QWidget *parent, std::function<void(QString)> open)
        : QDockWidget("ASF 差异空间诊断", parent), points(d), canvas(m), load(open) {
        setObjectName("LosAsfDock");
        outline = new QgsRubberBand(canvas, Qgis::GeometryType::Line);
        outline->setColor(QColor("#fc8500"));
        outline->setWidth(3);
        connect(this, &QDockWidget::visibilityChanged, this, [this](bool v) {
            if (!v)
                outline->reset(Qgis::GeometryType::Line);
        });
        auto body = new QWidget;
        setWidget(body);
        auto layout = new QVBoxLayout(body);
        auto row = new QHBoxLayout;
        layout->addLayout(row);
        auto button = [&](QString name, std::function<void()> fn) {
            auto b = new QPushButton(name);
            if (name == QStringLiteral("新建诊断")) b->setIcon(IconManager::icon("asf/arrows-diff"));
            if (name == QStringLiteral("高清 PNG")) b->setIcon(IconManager::icon("asf/photo"));
            if (name == QStringLiteral("质量报告")) b->setIcon(IconManager::icon("asf/report-analytics"));
            if (name == QStringLiteral("全景")) b->setIcon(IconManager::icon("map/maximize"));
            
            row->addWidget(b);
            connect(b, &QPushButton::clicked, this, fn);
        };
        button("新建诊断", [this] { begin(); });
        button("取消计算", [this] {
            if (flag)
                *flag = true;
        });
        mode->addItems({"左右卷帘", "共同基准本地", "共同基准 ASF", "差值", "差异分级", "散点密度",
                        "差值直方图", "累计概率", "高程散点", "相干性散点", "边界距离", "可靠等级",
                        "绝对差累计概率", "等级超限率"});
        row->addWidget(mode);
        auto slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 100);
        slider->setValue(50);
        row->addWidget(slider);
        connect(slider, &QSlider::valueChanged, this, [this](int n) {
            view->fraction = n * .01;
            view->update();
        });
        connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
            view->mode = i;
            view->update();
        });
        button("全景", [this] { view->home(); });
        row->addWidget(only);
        connect(only, &QCheckBox::toggled, this, [this](bool on) { model->reload(view->data, on); });
        button("输出目录", [this] {
            if (view->data)
                QDesktopServices::openUrl(QUrl::fromLocalFile(view->data->path));
        });
        button("高清 PNG", [this] {
            if (!view->data)
                return;
            auto f = QFileDialog::getSaveFileName(this, "保存当前视图", view->data->path + "/preview.png",
                                                  "PNG (*.png)");
            if (!f.isEmpty() && (!f.endsWith(".png", Qt::CaseInsensitive) || !view->hd().save(f, "PNG")))
                QMessageBox::warning(this, "PNG", "保存失败，请使用 .png");
        });
        button("退出", [this] { hide(); });
        auto filter = new QHBoxLayout;
        layout->addLayout(filter);
        row = filter;
        auto id = new QLineEdit;
        id->setPlaceholderText("精确 ID");
        id->setMaximumWidth(92);
        row->addWidget(id);
        auto count = new QSpinBox;
        count->setRange(1, INT_MAX);
        count->setPrefix("最少像元 ");
        row->addWidget(count);
        auto edge = new QSpinBox;
        edge->setRange(0, INT_MAX);
        edge->setPrefix("距边界 ≤ ");
        edge->setSpecialValueText("不限边界距离");
        row->addWidget(edge);
        auto peak = new QDoubleSpinBox;
        peak->setRange(0, 100000);
        peak->setPrefix("峰值 ≥ ");
        peak->setSuffix(" mm");
        row->addWidget(peak);
        auto updateFilter = [=] {
            outline->reset(Qgis::GeometryType::Line);
            view->selected = -1;
            view->update();
            model->minCount = count->value();
            model->maxEdge = edge->value();
            model->minPeak = peak->value();
            model->search = id->text().trimmed();
            model->reload(view->data, only->isChecked());
            if (!model->ids.isEmpty())
                table->selectRow(0);
            detail->setText("筛选结果 " + num(model->ids.size()));
        };
        settings = [=](bool save) {
            if (!view->data)
                return;
            QSettings cfg("Qt_InSAR", "ASFReview");
            cfg.beginGroup(QString::fromLatin1(
                QCryptographicHash::hash(view->data->path.toUtf8(), QCryptographicHash::Sha256).toHex()));
            auto bind = [&](QString key, int value, int fallback) {
                if (save)
                    cfg.setValue(key, value);
                return cfg.value(key, fallback).toInt();
            };
            if (save) {
                cfg.setValue("id", model->search);
                cfg.setValue("peak", model->minPeak);
                bind("mode", mode->currentIndex(), 0);
                bind("slider", slider->value(), 50);
                bind("only", only->isChecked(), 0);
                bind("count", model->minCount, 1);
                bind("edge", model->maxEdge, 0);
                bind("key", model->sortKey, 7);
                bind("order", int(model->order), 1);
                return;
            }
            mode->setCurrentIndex(qBound(0, bind("mode", 0, 0), mode->count() - 1));
            slider->setValue(bind("slider", 0, 50));
            count->setValue(bind("count", 0, 1));
            edge->setValue(bind("edge", 0, 0));
            peak->setValue(cfg.value("peak", 0).toDouble());
            id->setText(cfg.value("id", "").toString());
            only->setChecked(bind("only", 0, 0));
            table->sortByColumn(qBound(0, bind("key", 0, 7), model->columnCount() - 1),
                                bind("order", 0, 1) ? Qt::DescendingOrder : Qt::AscendingOrder);
            updateFilter();
        };
        connect(this, &QDockWidget::visibilityChanged, this, [this](bool shown) {
            if (!shown)
                settings(true);
        });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { settings(true); });
        button("筛选", updateFilter);
        connect(id, &QLineEdit::returnPressed, this, updateFilter);
        button("重置", [=] {
            id->clear();
            count->setValue(1);
            edge->setValue(0);
            peak->setValue(0);
            only->setChecked(false);
            updateFilter();
        });
        button("浮动 / 停靠", [this] {
            showNormal();
            setFloating(!isFloating());
        });
        button("最大化 / 还原", [this] {
            if (isMaximized())
                showNormal();
            else {
                setFloating(true);
                showMaximized();
            }
        });
        button("质量报告", [this] {
            if (!view->data)
                return;
            auto f = QFileDialog::getSaveFileName(this, "导出报告", view->data->path + "/ASF.html",
                                                  "HTML (*.html)");
            if (f.isEmpty() || !f.endsWith(".html", Qt::CaseInsensitive))
                return;
            try {
                asf::writeFile(f, asf::reportHtml(*view->data).toUtf8());
            } catch (const std::exception &e) {
                QMessageBox::warning(this, "ASF", QString::fromUtf8(e.what()));
            }
        });
        row->addStretch();
        layout->addWidget(status);
        status->setText("选中可见 LOS 位移波段，点击新建诊断。只读分析，原产品不变。");
        auto split = new QSplitter;
        layout->addWidget(split);
        split->addWidget(view);
        split->addWidget(table);
        split->setSizes({780, 820});
        model->setParent(table);
        table->setModel(model);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setMinimumSize(310, 230);
        table->horizontalHeader()->setDefaultSectionSize(148);
        table->sortByColumn(7, Qt::DescendingOrder);
        table->setSortingEnabled(true);
        connect(table, &QTableView::doubleClicked, this, [this](QModelIndex i) { locate(i.row()); });
        view->pick = [this](int id) {
            for (int i = 0; i < model->ids.size(); i++)
                if (view->data->patches[model->ids[i]].id == id) {
                    table->selectRow(i);
                    locate(i);
                    return;
                }
        };
        view->describe = [this](QString text) { detail->setText(text); };
        layout->addWidget(detail);
        detail->setMinimumWidth(0);
        detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        detail->setText("双击斑块定位峰值，滚轮缩放，右键拖动，左键选斑块");
    }
};
} // namespace losprobe
