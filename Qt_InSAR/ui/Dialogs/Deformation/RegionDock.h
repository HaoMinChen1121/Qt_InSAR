#pragma once
#include "ui/Ribbon/IconManager.h"
#include "ui/Dialogs/Deformation/PointDock.h"
#include <QTabBar>
#include <QScrollArea>
#include <QSignalBlocker>
#include "ui/Dialogs/Deformation/RegionPlot.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QCheckBox>
#include <QSplitter>
#include <QDoubleSpinBox>
namespace losprobe {
class Regions : public QDockWidget {
  public: void cancelForExit(){if(cancel)cancel->store(true);}
  private:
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
        clearGraphics();
        vertices.clear();
        band->reset(Qgis::GeometryType::Polygon);
        if (canvas->mapTool() == tool) {
            if (previous)
                canvas->setMapTool(previous.data());
            else
                canvas->unsetMapTool(tool);
        }
    }
    QTabBar *tabs = new QTabBar;
    QVector<QgsRubberBand *> outlines;
    QVector<QGraphicsSimpleTextItem *> names;
    QVector<QgsGeometry> shapes;
    QGraphicsPixmapItem *pixels = nullptr;
    QPointF origin, dx, dy;
    void clearPixels() {
        delete pixels;
        pixels = nullptr;
        plot->first = plot->last = -1;
        plot->update();
    }
    void clearGraphics() {
        clearPixels();
        qDeleteAll(outlines);
        qDeleteAll(names);
        outlines.clear();
        names.clear();
        shapes.clear();
    }
    void position() {
        auto map = canvas->getCoordinateTransform();
        auto screen = [&](QPointF a) {
            auto t = map->transform(a.x(), a.y());
            return QPointF(t.x(), t.y());
        };
        if (pixels) {
            auto a = screen(origin), b = screen(origin + dx) - a, c = screen(origin + dy) - a;
            pixels->setTransform(QTransform(b.x(), b.y(), c.x(), c.y(), a.x(), a.y()));
        }
        for (int i = 0; i < names.size(); ++i)
            if (names[i]) {
                auto a = shapes[i].boundingBox().center();
                names[i]->setPos(screen({a.x(), a.y()}) + QPointF(4, -19));
            }
    }
    void highlight() {
        clearGraphics();
        if (mode || !isVisible() || plot->data.isEmpty())
            return;
        band->reset(Qgis::GeometryType::Polygon);
        guard([&] {
            QgsCoordinateTransform trans(QgsCoordinateReferenceSystem::fromWkt(wkt),
                                         canvas->mapSettings().destinationCrs(), QgsProject::instance());
            for (int i = 0; i < plot->data.size(); ++i) {
                auto z = plot->data[i].zone;
                if (z.wkt.isEmpty()) {
                    shapes << QgsGeometry();
                    names << nullptr;
                    continue;
                }
                auto g = QgsGeometry::fromWkt(z.wkt);
                g.transform(trans);
                shapes << g;
                auto edge = new QgsRubberBand(canvas, Qgis::GeometryType::Polygon);
                outlines << edge;
                auto c = RegionPlot::color(i);
                edge->setStrokeColor(c);
                edge->setWidth(i == plot->index ? 4 : 2);
                auto tag = canvas->scene()->addSimpleText(z.name);
                names << tag;
                tag->setBrush(c);
                tag->setZValue(110);
                auto f = tag->font();
                f.setBold(true);
                tag->setFont(f);
                auto shadow = new QGraphicsDropShadowEffect;
                shadow->setOffset(0);
                shadow->setBlurRadius(4);
                shadow->setColor(Qt::white);
                tag->setGraphicsEffect(shadow);
                c.setAlpha(i == plot->index ? 44 : 10);
                edge->setFillColor(c);
                edge->setToGeometry(g, static_cast<QgsVectorLayer *>(nullptr));
            }
            position();
        });
    }
    bool eventFilter(QObject *obj, QEvent *ev) override {
        if (obj == canvas->viewport() && isVisible() && !mode && !cancel &&
            ev->type() == QEvent::MouseButtonPress) {
            auto e = static_cast<QMouseEvent *>(ev);
            if (e->button() == Qt::LeftButton && e->modifiers().testFlag(Qt::AltModifier)) {
                auto pt = canvas->getCoordinateTransform()->toMapCoordinates(e->pos().x(), e->pos().y());
                for (int i = shapes.size() - 1; i >= 0; --i)
                    if (!shapes[i].isEmpty() && shapes[i].contains(&pt)) {
                        table->selectRow(i);
                        return true;
                    }
            }
        }
        return QDockWidget::eventFilter(obj, ev);
    }
    void mapBins(int a, int b) {
        if (cancel || mode)
            return;
        clearPixels();
        if (a < 0) {
            describe();
            return;
        }
        ensure(points->active().absolutePath() == path, "请选中当前统计的 LOS 产品");
        ensure(canvas->mapSettings().destinationCrs() == QgsCoordinateReferenceSystem::fromWkt(wkt),
               "分箱高亮需要地图与 LOS 坐标系一致");
        struct ImageResult {
            QImage image;
            QString error;
            int count = 0;
            QPointF o, x, y;
        };
        auto watcher = new QFutureWatcher<ImageResult>(this);
        auto flag = std::make_shared<std::atomic_bool>(false);
        cancel = flag;
        auto l = plot->limits;
        auto k = plot->kind;
        auto idx = plot->index;
        auto z = plot->data[idx].zone;
        controls->setEnabled(false);
        status->setText("正在定位区间内像元…");
        connect(watcher, &QFutureWatcher<ImageResult>::finished, this, [this, watcher, a, b, k, idx] {
            auto result = watcher->result();
            watcher->deleteLater();
            controls->setEnabled(true);
            bool skip = cancel->load() || !isVisible() || idx != plot->index || k != plot->kind;
            cancel.reset();
            if (skip) {
                describe();
                return;
            }
            if (!result.error.isEmpty()) {
                status->setText(result.error);
                return;
            }
            if (canvas->mapSettings().destinationCrs() != QgsCoordinateReferenceSystem::fromWkt(wkt)) {
                describe();
                return;
            }
            origin = result.o;
            dx = result.x;
            dy = result.y;
            pixels = canvas->scene()->addPixmap(QPixmap::fromImage(result.image));
            pixels->setZValue(30);
            pixels->setAcceptedMouseButtons(Qt::NoButton);
            position();
            plot->first = a;
            plot->last = b;
            plot->update();
            status->setText(QString("%1   [%2, %3%4 mm    %5 像元    %6 km²    右键图表清除")
                                .arg(plot->data[idx].zone.name, num(plot->edge(a)), num(plot->edge(b + 1)),
                                     b + 1 == plot->limits.bins ? "]" : ")")
                                .arg(result.count)
                                .arg(result.count * plot->data[idx].area, 0, 'f', 4));
        });
        watcher->setFuture(QtConcurrent::run([dir = QDir(path), z, l, k, a, b, flag] {
            ImageResult result;
            try {
                Product p(dir);
                ensure(qint64(p.w) * p.h < INT_MAX, "网格太大");
                QVector<uchar> mask(p.w * p.h, 0);
                auto r = analyzeRegion(p, z, l, *flag, k, a, b, &mask);
                result.count = r.hitCount;
                result.image = QImage(p.w, p.h, QImage::Format_ARGB32);
                ensure(!result.image.isNull(), "内存不足");
                for (int y = 0; y < p.h; y++) {
                    auto dest = reinterpret_cast<QRgb *>(result.image.scanLine(y));
                    for (int x = 0; x < p.w; x++)
                        dest[x] = mask[y * p.w + x] ? qRgba(255, 174, 0, 220) : 0;
                }
                result.o = {p.gt[0], p.gt[3]};
                result.x = {p.gt[1], p.gt[4]};
                result.y = {p.gt[2], p.gt[5]};
            } catch (const std::exception &e) {
                result.error = QString::fromUtf8(e.what());
            }
            return result;
        }));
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
                       .arg(r.metrics[0].toDouble(), 0, 'f', 4)
                       .arg(r.metrics[1].toDouble(), 0, 'f', 4)
                       .arg(r.metrics[2].toDouble(), 0, 'f', 4)
                       .arg(r.metrics[3].toDouble(), 0, 'f', 4)
                       .arg(r.metrics[5].toDouble(), 0, 'f', 4);
        status->setText(
            status->fontMetrics().elidedText(msg, Qt::ElideRight, qMax(400, status->width() - 12)));
        status->setToolTip(msg);
    }
    void refresh() {
        QSignalBlocker block(table);
        const QVector<QVector<int>> groups = {{0, 3, 6, 7, 8, 17, 9, 16, 1, 2, 4, 5, 18},
                                              {0, 9, 10, 11, 12, 7, 13, 14, 15, 16},
                                              {0, 4, 19, 20, 21, 22, 23, 24},
                                              {0, 3, 25, 26, 27, 28, 29, 30, 31}};
        int group = tabs->currentIndex();
        for (int j = 0; j < table->columnCount(); j++)
            table->setColumnHidden(j, !groups[group].contains(j));
        table->setRowCount(plot->data.size());
        for (int i = 0; i < plot->data.size(); i++) {
            auto &r = plot->data[i];
            auto row = regionRow(r, group == 2 ? 0 : group == 3 ? 3 : plot->kind);
            row.prepend(r.zone.name);
            for (int j = 0; j < row.size(); j++) {
                auto cell = new QTableWidgetItem(row[j]);
                cell->setToolTip(row[j]);
                if (j > 0 && !row[j].isEmpty())
                    cell->setText(j <= 3 || j == 29 ? row[j] : QString::number(row[j].toDouble(), 'f', 4));
                if (j == 0)
                    cell->setForeground(RegionPlot::color(i));
                else
                    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table->setItem(i, j, cell);
            }
        }
        if (!plot->data.isEmpty())
            table->selectRow(plot->index);
        table->resizeColumnsToContents();
        table->horizontalHeader()->setStretchLastSection(true);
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
                    int oldSize = plot->data.size();
                    plot->data = result.data;
                    plot->index = oldSize == result.data.size()
                                      ? qBound(0, plot->index, result.data.size() - 1)
                                      : result.data.size() - 1;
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
                   target.fileName().compare("report.json", Qt::CaseInsensitive) != 0 &&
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
            int height = 800 + (plot->overlay ? plot->data.size() * 28 : 0);
            QImage img(3000, height * 2, QImage::Format_RGB32);
            ensure(!img.isNull(), "导出图像内存不足");
            img.fill(Qt::white);
            img.setDotsPerMeterX(11811);
            img.setDotsPerMeterY(11811);
            QPainter painter(&img);
            painter.scale(2, 2);
            painter.setPen(QColor("#253e55"));
            painter.drawText(12, 22,
                             QFileInfo(path).fileName() + "    LOS    " + plot->data[plot->index].zone.name);
            painter.translate(0, 32);
            plot->renderChart(painter, {1500, height - 32});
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
        auto scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        layout->addWidget(scroll);
        auto top = new QVBoxLayout(controls);
        top->setContentsMargins(0, 0, 0, 0);
        auto row = new QHBoxLayout;
        top->addLayout(row);
        auto button = [&](QString text, std::function<void()> fn) {
            auto b = new QPushButton(text);
            if (text == QStringLiteral("矩形")) b->setIcon(IconManager::icon("los/rectangle"));
            if (text == QStringLiteral("多边形")) b->setIcon(IconManager::icon("los/polygon"));
            if (text == QStringLiteral("CSV")) b->setIcon(IconManager::icon("asf/table-export"));
            if (text == QStringLiteral("PNG")) b->setIcon(IconManager::icon("asf/photo"));
            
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
        button("最大化", [this] {
            setFloating(true);
            showMaximized();
        });
        button("停靠", [this] {
            if (isFloating()) {
                showNormal();
                setFloating(false);
                raise();
            }
        });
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
        row = new QHBoxLayout;
        top->addLayout(row);
        auto chart = new QComboBox;
        chart->addItems({"频率 (%)", "频数", "累计分布 CDF", "箱线图"});
        row->addWidget(chart);
        connect(chart, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int n) {
            clearPixels();
            plot->style = n;
            describe();
        });
        auto toggle = [&](QString label, bool *state) {
            auto cb = new QCheckBox(label);
            cb->setChecked(true);
            row->addWidget(cb);
            connect(cb, &QCheckBox::toggled, this, [this, state](bool on) {
                *state = on;
                plot->update();
            });
        };
        toggle("零值线", &plot->zero);
        toggle("均值线", &plot->mean);
        toggle("中位数线", &plot->median);
        button("推荐分箱", [this] {
            ensure(!plot->data.isEmpty(), "请先计算区域");
            double lower = 1e100, upper = -1e100;
            int count = 0;
            for (int i = 0; i < plot->data.size(); ++i)
                if (plot->overlay || i == plot->index) {
                    auto &s = plot->data[i].series[plot->kind];
                    if (!s.n)
                        continue;
                    lower = qMin(lower, s.values[3].toDouble());
                    upper = qMax(upper, s.values[10].toDouble());
                    count = qMax(count, s.n);
                }
            ensure(count > 0, "没有样本");
            double step = tick261(qMax(.01, upper - lower) / 10);
            lo->setValue(std::floor(lower / step) * step - step);
            hi->setValue(std::ceil(upper / step) * step + step);
            bins->setValue(qBound(10, int(std::ceil(2 * std::cbrt(double(count)))), 256));
            status->setText("已按极值和 Rice 规则推荐参数，点重算应用");
        });
        row->addWidget(new QLabel("拖动选箱，右键清除  ·  Alt + 单击地图选区"));
        row->addStretch();
        scroll->setWidget(controls);
        scroll->setFixedHeight(top->sizeHint().height() + 20);
        plot->select = [this](int a, int b) { guard([&] { mapBins(a, b); }); };
        canvas->viewport()->installEventFilter(this);
        connect(canvas, &QgsMapCanvas::extentsChanged, this, [this] { position(); });
        connect(canvas, &QgsMapCanvas::destinationCrsChanged, this, [this] { highlight(); });

        auto split = new QSplitter(Qt::Horizontal);
        layout->addWidget(split);
        auto left = new QWidget;
        auto area = new QVBoxLayout(left);
        area->setContentsMargins(0, 0, 0, 0);
        for (auto name : {"基础统计", "分位数", "本地面积", "ASF 对照"})
            tabs->addTab(name);
        area->addWidget(tabs);
        area->addWidget(table);
        split->addWidget(left);
        split->setChildrenCollapsible(false);
        connect(tabs, &QTabBar::currentChanged, this, [this](int) { refresh(); });
        connect(table, &QTableWidget::cellDoubleClicked, this, [this](int i, int) {
            if (i >= 0 && i < shapes.size() && !shapes[i].isEmpty()) {
                auto rect = shapes[i].boundingBox();
                rect.scale(1.5);
                canvas->setExtent(rect);
                canvas->refresh();
            }
        });
        split->addWidget(plot);
        plot->setMinimumSize(450, 245);
        auto h = regionFields();
        h.prepend("研究区");
        table->setColumnCount(h.size());
        table->setHorizontalHeaderLabels(h);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->setDefaultSectionSize(27);
        table->setMinimumSize(360, 184);
        split->setSizes({840, 1050});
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
