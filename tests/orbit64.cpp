#include "auxdata/Orbit.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QNetworkProxy>
#include <QTimer>
#include <cassert>
using namespace auxdata;
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc < 3)
        return 2;
    QUrl proxy(qEnvironmentVariable("HTTPS_PROXY"));
    if (proxy.isValid() && !proxy.host().isEmpty())
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, proxy.host(), proxy.port(8080)));
    Scene s =
        readManifest("<root><platform><familyName>SENTINEL-1</familyName><number>A</number></"
                     "platform><productType>SLC</"
                     "productType><acquisitionPeriod><startTime>2021-11-18T12:50:26.123456</"
                     "startTime><stopTime>2021-11-18T12:50:53</stopTime></acquisitionPeriod></root>");
    assert(s.valid() && s.mission == "S1A" && s.start.time().msec() == 123);
    OrbitManager m;
    Request r;
    r.cache = argv[1];
    r.mode = QString(argv[2]) == "online" ? Mode::Automatic : Mode::LocalOnly;
    r.scene = s;
    r.scene.start =
        QDateTime::fromString(QString(argv[3] ? argv[3] : "2021-11-18T12:50:26Z"), Qt::ISODate);
    r.scene.stop = r.scene.start.addSecs(27);
    QObject::connect(&m, &OrbitManager::log, [](QString s) { qInfo() << s; });
    QObject::connect(&m, &OrbitManager::finished, [&](const Result &o) {
        qInfo() << o.success << o.file << o.message << o.source << o.states;
        if (o.success) {
            QFile f(o.path);
            assert(f.open(QIODevice::ReadOnly));
            auto data = f.readAll();
            assert(!inspect(data.left(data.size() / 2), o.file, r).success);
            auto wrong = r;
            wrong.scene.mission = "S1B";
            assert(!covers(o.file, o.type, wrong));
            data.replace("Sentinel-1A", "Sentinel-1B");
            assert(!inspect(data, o.file, r).success);
        }
        app.exit(o.success ? 0 : 1);
    });
    QTimer::singleShot(0, [&]() { m.resolve(r); });
    return app.exec();
}
