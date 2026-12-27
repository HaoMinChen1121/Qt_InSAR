#pragma once
#include "PointDock.h"
#include "RegionPlot.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QCheckBox>
#include <QSplitter>
#include <QDoubleSpinBox>
namespace losprobe {
class Regions : public QDockWidget {
    Dock *points;
    QgsMapCanvas *canvas;
    QgsMapToolEmitPoint *tool;
    QPointer<QgsMapTool> previous;
    QgsRubberBand *band;
    QgsPolylineXY vertices;
    int mode = 0;
    RegionPlot *plot = new RegionPlot;
    QTableWidget *table = new QTableWidget;
    QComboBox *kind = new QComboBox;
    QCheckBox *filter = new QCheckBox("按本地范围筛选"), *overlay = new QCheckBox("全部叠加");
    QSpinBox *grade = new QSpinBox, *bins = new QSpinBox;
    QDoubleSpinBox *zero = new QDoubleSpinBox, *limit = new QDoubleSpinBox, *lo = new QDoubleSpinBox,
                   *hi = new QDoubleSpinBox;
    QLabel *status = new QLabel;
    QWidget *controls = new QWidget;
    QString identity, wkt, path;
    std::shared_ptr<std::atomic_bool> cancel;
    struct Batch {
        QVector<RegionResult> data;
        QString error;
    };
    template <class F> void guard(F f) {
        try {
            f();
        } catch (const QgsCsException &) {
            status->setText("坐标转换失败");
        } catch (const std::exception &e) {
            status->setText(QString::fromUtf8(e.what()));
        }
    }
    QVector<Zone> zones() {
        QVector<Zone> v;
        for (auto &r : plot->data)
            v << r.zone;
        return v;
    }
    void stop() {
        mode = 0;
        vertices.clear();
        band->reset(Qgis::GeometryType::Polygon);
        if (canvas->mapTool() == tool) {
            if (previous)
                canvas->setMapTool(previous.data());
            else
                canvas->unsetMapTool(tool);
        }
    }
    void highlight() {
        band->reset(Qgis::GeometryType::Polygon);
        int i = plot->index;
        if (!isVisible() || i < 0 || i >= plot->data.size())
            return;
        auto z = plot->data[i].zone;
        if (!z.wkt.isEmpty())
            band->setToGeometry(QgsGeometry::fromWkt(z.wkt), QgsCoordinateReferenceSystem::fromWkt(wkt));
    }
    void describe() {
        if (plot->index < 0 || plot->index >= plot->data.size()) {
            status->setText("请选中可见 LOS 波段，点击全图或绘制研究区");
            return;
        }
        auto &r = plot->data[plot->index];
        QString msg = QFileInfo(path).fileName() + " · " + r.zone.name + "   本地 " + num(r.series[0].n) +
                      "   配对 " + num(r.series[3].n);
        if (!r.metrics.isEmpty())
            msg += QString("   Bias %1   MAE %2   RMSE %3   |差| P95 %4 mm   超阈值 %5 km²")
                       .arg(r.metrics[0], r.metrics[1], r.metrics[2], r.metrics[3], r.metrics[5]);
        status->setText(
            status->fontMetrics().elidedText(msg, Qt::ElideRight, qMax(400, status->width() - 12)));
        status->setToolTip(msg);
    }
    void refresh() {
        QSignalBlocker block(table);
        table->setRowCount(plot->data.size());
        for (int i = 0; i < plot->data.size(); i++) {
            auto &r = plot->data[i];
            auto row = regionRow(r, plot->kind);
            row.prepend(r.zone.name);
            for (int j = 0; j < row.size(); j++) {
                auto cell = new QTableWidgetItem(row[j]);
                cell->setToolTip(row[j]);
                if (j > 0 && !row[j].isEmpty())
                    cell->setText(QString::number(row[j].toDouble(), 'g', 8));
                table->setItem(i, j, cell);
            }
        }
        if (!plot->data.isEmpty())
            table->selectRow(plot->index);
        table->resizeColumnsToContents();
        plot->update();
        if (!mode) {
            highlight();
            describe();
        }
    }
    Limits settings() {
        return {grade->value(), bins->value(), zero->value(),      limit->value(),
                lo->value(),    hi->value(),   filter->isChecked()};
    }
    void apply(Limits l) {
        grade->setValue(l.grade);
        bins->setValue(l.bins);
        zero->setValue(l.zero);
        limit->setValue(l.limit);
        lo->setValue(l.lo);
        hi->setValue(l.hi);
        filter->setChecked(l.filter);
    }
    void run(QVector<Zone> zs, bool replace = false) {
        ensure(!cancel && !zs.isEmpty(), "请先添加区域");
        auto dir = points->active();
        Product p(dir);
        ensure(replace || plot->data.isEmpty() || identity == p.identity, "切换产品前请保存并清空区域");
        auto l = settings();
        ensure(l.lo < l.hi, "下限须小于上限");
        stop();
        auto flag = std::make_shared<std::atomic_bool>(false);
        cancel = flag;
        controls->setEnabled(false);
        status->setText("正在统计，可取消…");
        auto watcher = new QFutureWatcher<Batch>(this);
        connect(watcher, &QFutureWatcher<Batch>::finished, this,
                [this, watcher, l, id = p.identity, proj = p.wkt, dir] {
                    auto result = watcher->result();
                    watcher->deleteLater();
                    controls->setEnabled(true);
                    bool aborted = cancel->load();
                    cancel.reset();
                    if (aborted || !result.error.isEmpty()) {
                        status->setText(aborted ? "已取消" : result.error);
                        highlight();
                        return;
                    }
                    identity = id;
                    wkt = proj;
                    path = dir.absolutePath();
                    plot->limits = l;
                    plot->data = result.data;
                    plot->index = result.data.size() - 1;
                    refresh();
                });
        watcher->setFuture(QtConcurrent::run([zs, l, dir, flag] {
            Batch out;
            try {
                Product src(dir);
                for (auto z : zs)
                    out.data << analyzeRegion(src, z, l, *flag);
            } catch (const std::exception &e) {
                out.error = QString::fromUtf8(e.what());
            }
            return out;
        }));
    }
    void begin(int m) {
        Product p(points->active());
        ensure(plot->data.isEmpty() || p.identity == identity, "请先清空旧产品区域");
        stop();
        mode = m;
        previous = canvas->mapTool();
        canvas->setMapTool(tool);
        status->setText(m == 1 ? "左键点击两个对角点，Esc 取消" : "左键添加顶点，右键完成，Esc 取消");
    }
    void click(QgsPointXY pt, Qt::MouseButton b) {
        if (!mode)
            return;
        if (b == Qt::LeftButton) {
            vertices << pt;
            band->addPoint(pt);
        }
        if (mode == 1 && vertices.size() == 2) {
            auto a = vertices.first(), c = vertices.last();
            vertices = {a, QgsPointXY(c.x(), a.y()), c, QgsPointXY(a.x(), c.y())};
        } else if (mode != 2 || b != Qt::RightButton)
            return;
        ensure(vertices.size() >= 3, "至少三个顶点");
        vertices << vertices.first();
        auto g = QgsGeometry::fromPolygonXY({vertices});
        stop();
        Product p(points->active());
        g.transform(QgsCoordinateTransform(canvas->mapSettings().destinationCrs(),
                                           QgsCoordinateReferenceSystem::fromWkt(p.wkt),
                                           QgsProject::instance()));
        auto v = zones();
        v.append(Zone{QString("ROI-%1").arg(v.size() + 1), g.asWkt(14)});
        run(v);
    }
    void checkTarget(QString file, QString suffix) {
        QFileInfo target(file);
        ensure(target.suffix().toLower() == suffix, "请使用 ." + suffix + " 扩展名");
        ensure(!target.isSymLink() &&
                   target.fileName().compare("displacement_quality.json", Qt::CaseInsensitive) != 0,
               "不能覆盖产品元数据或链接");
    }
    void store() {
        ensure(!plot->data.isEmpty(), "请先添加区域");
        auto l = plot->limits;
        QJsonArray list;
        for (auto z : zones())
            list.append(QJsonObject{{"name", z.name}, {"geometry", z.wkt}});
        auto file = QFileDialog::getSaveFileName(this, "保存区域", "regions.json", "JSON (*.json)");
        if (file.isEmpty())
            return;
        checkTarget(file, "json");
        stage::save(file, {{"product", identity},
                           {"crs", wkt},
                           {"regions", list},
                           {"grade", l.grade},
                           {"bins", l.bins},
                           {"zero", l.zero},
                           {"limit", l.limit},
                           {"lo", l.lo},
                           {"hi", l.hi},
                           {"filter", l.filter}});
    }
    void restore() {
        if (!plot->data.isEmpty() &&
            QMessageBox::question(this, "恢复区域", "恢复后会替换当前区域，继续吗？") != QMessageBox::Yes)
            return;
        auto file = QFileDialog::getOpenFileName(this, "恢复区域", {}, "JSON (*.json)");
        if (file.isEmpty())
            return;
        auto o = stage::read(file);
        Product p(points->active());
        ensure(p.identity == o["product"].toString() && p.wkt == o["crs"].toString(), "区域产品不匹配");
        QVector<Zone> v;
        for (auto a : o["regions"].toArray()) {
            auto obj = a.toObject();
            ensure(obj["geometry"].isString(), "区域记录无效");
            v.append(Zone{obj["name"].toString(), obj["geometry"].toString()});
        }
        apply({o["grade"].toInt(), o["bins"].toInt(), o["zero"].toDouble(), o["limit"].toDouble(),
               o["lo"].toDouble(), o["hi"].toDouble(), o["filter"].toBool()});
        run(v, true);
    }
    void output(bool png) {
        ensure(!plot->data.isEmpty(), "没有可导出的区域");
        auto file = QFileDialog::getSaveFileName(this, "导出", png ? "LOS_histogram.png" : "LOS_regions.csv",
                                                 png ? "PNG (*.png)" : "CSV (*.csv)");
        if (file.isEmpty())
            return;
        checkTarget(file, png ? "png" : "csv");
        QSaveFile f(file);
        ensure(f.open(QIODevice::WriteOnly), "无法写入");
        if (png) {
            QImage img(3000, 1600, QImage::Format_RGB32);
            img.setDotsPerMeterX(11811);
            img.setDotsPerMeterY(11811);
            QPainter painter(&img);
            painter.scale(2, 2);
            plot->renderChart(painter, {1500, 800});
            painter.end();
            ensure(img.save(&f, "PNG"), "PNG 写入失败");
        } else {
            f.write("\xef\xbb\xbf");
            auto l = plot->limits;
            QStringList header = {"产品",     "区域", "序列", "最低等级", "近零±mm",  "差阈值mm",
                                  "范围筛选", "下限", "上限", "箱数",     "低于范围", "高于范围"};
            header += regionFields();
            for (int j = 0; j < l.bins; j++)
                header << QString("箱%1计数").arg(j + 1);
            f.write(csv(header));
            for (auto &r : plot->data)
                for (int k = 0; k < 4; k++) {
                    auto &s = r.series[k];
                    QStringList row = {path,        r.zone.name,  seriesNames()[k], num(l.grade),
                                       num(l.zero), num(l.limit), num(l.filter),    num(l.lo),
                                       num(l.hi),   num(l.bins),  num(s.below),     num(s.above)};
                    row += regionRow(r, k);
                    for (int n : s.freq)
                        row << num(n);
                    f.write(csv(row));
                }
        }
        ensure(f.commit(), "保存失败");
    }

  public:
    Regions(Dock *d, QgsMapCanvas *c, QWidget *parent)
        : QDockWidget("LOS 区域统计与直方图", parent), points(d), canvas(c) {
        setObjectName("LosRegionDock");
        tool = new QgsMapToolEmitPoint(c);
        band = new QgsRubberBand(c, Qgis::GeometryType::Polygon);
        band->setStrokeColor(QColor("#8928ba"));
        band->setFillColor(QColor(130, 50, 190, 32));
        band->setWidth(2);
        auto body = new QWidget;
        setWidget(body);
        auto layout = new QVBoxLayout(body);
        layout->addWidget(controls);
        auto top = new QVBoxLayout(controls);
        top->setContentsMargins(0, 0, 0, 0);
        auto row = new QHBoxLayout;
        top->addLayout(row);
        auto button = [&](QString text, std::function<void()> fn) {
            auto b = new QPushButton(text);
            row->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, fn] { guard(fn); });
        };
        button("全图", [this] {
            auto v = zones();
            for (auto z : v)
                if (z.wkt.isEmpty()) {
                    run(v);
                    return;
                }
            v.append(Zone{"全图", {}});
            run(v);
        });
        button("矩形", [this] { begin(1); });
        button("多边形", [this] { begin(2); });
        button("导入面", [this] {
            auto file = QFileDialog::getOpenFileName(this, "研究区", {}, "面矢量 (*.shp *.geojson *.json)");
            if (!file.isEmpty())
                run(zones() + importZones(file, Product(points->active()).wkt));
        });
        button("重算", [this] { run(zones()); });
        button("改名", [this] {
            if (plot->data.isEmpty())
                return;
            auto &z = plot->data[plot->index].zone;
            auto s = QInputDialog::getText(this, "区域", "名称", QLineEdit::Normal, z.name).trimmed();
            if (!s.isEmpty())
                z.name = s;
            refresh();
        });
        button("删除", [this] {
            if (!plot->data.isEmpty())
                plot->data.removeAt(plot->index);
            plot->index = 0;
            refresh();
        });
        button("清空", [this] {
            stop();
            plot->data.clear();
            plot->index = 0;
            refresh();
        });
        button("保存", [this] { store(); });
        button("恢复", [this] { restore(); });
        button("CSV", [this] { output(false); });
        button("PNG", [this] { output(true); });
        button("退出", [this] { hide(); });
        row->addStretch();
        row = new QHBoxLayout;
        top->addLayout(row);
        kind->addItems(seriesNames());
        row->addWidget(kind);
        row->addWidget(overlay);
        grade->setToolTip("调整参数后点重算，导出采用上次计算的参数");
        filter->setToolTip("默认仅限制直方图。勾选后本地位移范围同时限制统计样本。");
        grade->setRange(1, 5);
        bins->setRange(1, 512);
        for (auto s : {lo, hi, zero, limit}) {
            s->setRange(s == lo || s == hi ? -1e6 : 0, 1e6);
            s->setDecimals(3);
        }
        auto add = [&](QString label, QWidget *w) {
            row->addWidget(new QLabel(label));
            row->addWidget(w);
        };
        add("等级 ≥", grade);
        add("近零 ±mm", zero);
        add("|差| > mm", limit);
        add("箱数", bins);
        add("范围 mm", lo);
        add("至", hi);
        row->addWidget(filter);
        row->addStretch();
        apply({});
        auto split = new QSplitter(Qt::Vertical);
        layout->addWidget(split);
        split->addWidget(table);
        split->addWidget(plot);
        plot->setMinimumHeight(165);
        auto h = regionFields();
        h.prepend("研究区");
        table->setColumnCount(h.size());
        table->setHorizontalHeaderLabels(h);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setMinimumHeight(65);
        split->setSizes({95, 215});
        auto foot = new QHBoxLayout;
        layout->addLayout(foot);
        foot->addWidget(status, 1);
        status->setText("请先选中可见的 LOS 波段");
        auto abort = new QPushButton("取消");
        foot->addWidget(abort);
        connect(abort, &QPushButton::clicked, this, [this] {
            if (cancel)
                *cancel = true;
            else {
                stop();
                highlight();
                status->setText("已停止绘制");
            }
        });
        auto esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
        esc->setContext(Qt::WindowShortcut);
        esc->setEnabled(false);
        connect(esc, &QShortcut::activated, abort, &QPushButton::click);
        connect(this, &QDockWidget::visibilityChanged, this, [this, esc](bool on) {
            esc->setEnabled(on);
            if (!on)
                stop();
            else
                highlight();
        });
        connect(tool, &QgsMapToolEmitPoint::canvasClicked, this,
                [this](QgsPointXY pt, Qt::MouseButton b) { guard([&] { click(pt, b); }); });
        connect(table, &QTableWidget::currentCellChanged, this, [this](int i, int, int, int) {
            if (i >= 0) {
                plot->index = i;
                plot->update();
                if (!mode) {
                    highlight();
                    describe();
                }
            }
        });
        connect(kind, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
            plot->kind = i;
            refresh();
        });
        connect(overlay, &QCheckBox::toggled, this, [this](bool on) {
            plot->overlay = on;
            plot->update();
        });
    }
};
} // namespace losprobe
