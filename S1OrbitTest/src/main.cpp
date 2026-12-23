#include "auxdata/Orbit.h"
#include "dataaccess/impl/ZipStore.h"
#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSslSocket>
using namespace auxdata;
static Scene loadScene(const QString &path) {
    constexpr int limit = 8 * 1024 * 1024;
    if (path.endsWith(".zip", Qt::CaseInsensitive)) {
        auto z = ZipStore::open(path);
        if (!z)
            return {};
        QString entry;
        for (auto name : z->entryList()) {
            if (!name.endsWith("/manifest.safe", Qt::CaseInsensitive) && name != "manifest.safe")
                continue;
            if (!entry.isEmpty())
                return {};
            entry = name;
        }
        auto e = z->findEntry(entry);
        if (!e || !e->dataOffset || e->uncompressedSize > limit || e->compressedSize > limit)
            return {};
        auto bytes = z->readEntry(*e);
        return readManifest(QByteArray(reinterpret_cast<const char *>(bytes.data()), int(bytes.size())));
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > limit)
        return {};
    return readManifest(f.readAll());
}
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    QUrl proxy(qEnvironmentVariable("HTTPS_PROXY"));
    if (proxy.scheme() == "http" && !proxy.host().isEmpty())
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, proxy.host(), proxy.port(8080)));
    QWidget w;
    w.setWindowTitle("Sentinel-1  |  精密轨道获取测试  V1.0");
    w.resize(840, 620);
    auto layout = new QVBoxLayout(&w);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(12);
    auto input = new QGroupBox("产品与轨道缓存");
    layout->addWidget(input);
    auto form = new QGridLayout(input);
    QLineEdit product, cache;
    product.setReadOnly(true);
    product.setPlaceholderText("选择 Sentinel-1 SLC ZIP 或 SAFE 内的 manifest.safe");
    QPushButton browse("选择产品"), folder("选择目录");
    QLabel info("等待导入");
    info.setTextFormat(Qt::PlainText);
    QCheckBox allow("精密轨道不可用时允许 RESORB");
    form->addWidget(&product, 0, 0);
    form->addWidget(&browse, 0, 1);
    form->addWidget(&info, 1, 0, 1, 2);
    form->addWidget(&cache, 2, 0);
    form->addWidget(&folder, 2, 1);
    form->addWidget(&allow, 3, 0);
    auto row = new QHBoxLayout;
    layout->addLayout(row);
    QPushButton local("检查本地"), query("仅查询 ASF"), fetch("自动获取"), cancel("取消"),
        open("打开缓存"), save("导出 JSON");
    for (auto b : {&local, &query, &fetch, &cancel, &open, &save})
        row->addWidget(b);
    fetch.setDefault(true);
    QProgressBar bar;
    layout->addWidget(&bar);
    QLabel result("尚未获取轨道");
    result.setTextFormat(Qt::PlainText);
    result.setWordWrap(true);
    result.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(&result);
    QPlainTextEdit log;
    log.setReadOnly(true);
    layout->addWidget(&log);
    OrbitManager manager;
    Request r;
    QJsonObject report;
    auto note = [&](QString text) {
        log.appendPlainText(QTime::currentTime().toString("HH:mm:ss  ") + text);
    };
    auto busy = [&](bool yes) {
        input->setEnabled(!yes);
        cancel.setEnabled(yes);
        save.setEnabled(!yes && !report.isEmpty());
        open.setEnabled(!yes && !cache.text().isEmpty());
        for (auto b : {&local, &query, &fetch})
            b->setEnabled(!yes && r.scene.valid());
    };
    auto reset = [&]() {
        report = {};
        result.setText("尚未获取轨道");
        bar.setRange(0, 100);
        bar.setValue(0);
        busy(false);
    };
    auto load = [&](QString path) {
        product.setText(path);
        r.scene = loadScene(path);
        auto dir = QFileInfo(path).absoluteDir();
        if (dir.dirName().endsWith(".SAFE", Qt::CaseInsensitive))
            dir.cdUp();
        cache.setText(dir.absolutePath());
        reset();
        auto s = r.scene;
        info.setText(
            s.valid()
                ? QString("%1  %2 SLC   相对轨道 %3    %4 至 %5")
                      .arg(s.mission, s.mode, s.relative, s.start.toString(Qt::ISODateWithMs),
                           s.stop.toString(Qt::ISODateWithMs))
                : "无法读取 SLC 元数据，请检查产品和 zlib.dll / zlib1.dll，或直接选择 manifest.safe");
        note(info.text());
    };
    QObject::connect(&browse, &QPushButton::clicked, [&]() {
        auto path = QFileDialog::getOpenFileName(&w, "打开 SLC", {}, "Sentinel-1 (*.zip manifest.safe)");
        if (!path.isEmpty())
            load(path);
    });
    QObject::connect(&folder, &QPushButton::clicked, [&]() {
        auto dir =
            QFileDialog::getExistingDirectory(&w, "选择 POEORB 和 RESORB 的上级目录", cache.text());
        if (!dir.isEmpty())
            cache.setText(dir);
    });
    QObject::connect(&cache, &QLineEdit::textChanged, reset);
    QObject::connect(&allow, &QCheckBox::toggled, reset);
    QObject::connect(&open, &QPushButton::clicked,
                     [&]() { QDesktopServices::openUrl(QUrl::fromLocalFile(cache.text())); });
    auto run = [&](Mode mode) {
        reset();
        r.mode = mode;
        r.cache = cache.text().trimmed();
        r.allowRes = allow.isChecked();
        busy(true);
        bar.setRange(0, 0);
        manager.resolve(r);
    };
    QObject::connect(&local, &QPushButton::clicked, [&]() { run(Mode::LocalOnly); });
    QObject::connect(&query, &QPushButton::clicked, [&]() { run(Mode::SearchOnly); });
    QObject::connect(&fetch, &QPushButton::clicked, [&]() { run(Mode::Automatic); });
    QObject::connect(&cancel, &QPushButton::clicked, &manager, &OrbitManager::cancel);
    QObject::connect(&manager, &OrbitManager::log, note);
    QObject::connect(&manager, &OrbitManager::progress, [&](qint64 n, qint64 total) {
        if (total > 0) {
            bar.setRange(0, 100);
            bar.setValue(int(100. * n / total));
        }
    });
    QObject::connect(&manager, &OrbitManager::finished, [&](Result o) {
        QString start = o.begin.toString(Qt::ISODate), end = o.end.toString(Qt::ISODate);
        report = {{"product", product.text()},
                  {"mission", r.scene.mission},
                  {"startUTC", r.scene.start.toString(Qt::ISODateWithMs)},
                  {"stopUTC", r.scene.stop.toString(Qt::ISODateWithMs)},
                  {"verified", o.success},
                  {"status", o.message},
                  {"file", o.file},
                  {"source", o.source},
                  {"path", o.path},
                  {"type", o.type},
                  {"sha256", o.sha256},
                  {"osvCount", o.states},
                  {"validFrom", start},
                  {"validTo", end},
                  {"marginSeconds", r.margin}};
        result.setText(o.message + "  " + o.source + "  " + o.type + "\n" + o.file +
                       (o.success ? QString("\n%1 至 %2   %3 个状态向量").arg(start, end).arg(o.states)
                                  : QString()));
        note(result.text());
        bar.setRange(0, 100);
        bar.setValue(o.success ? 100 : 0);
        busy(false);
    });
    QObject::connect(&save, &QPushButton::clicked, [&]() {
        auto path = QFileDialog::getSaveFileName(&w, "轨道报告", "orbit.json", "JSON (*.json)");
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        auto data = QJsonDocument(report).toJson();
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
            note(f.errorString());
        else
            note(path);
    });
    reset();
    note(QString("Qt %1    TLS %2    %3")
             .arg(qVersion(), QSslSocket::supportsSsl() ? "可用" : "不可用",
                  QSslSocket::sslLibraryVersionString()));
    if (argc > 1)
        load(app.arguments().at(1));
    w.show();
    return app.exec();
}
