#include <QTemporaryFile>
#include "auxdata/Orbit.h"
#include <QDir>
#include <QNetworkProxyFactory>
#include <QSaveFile>
#include <QSslSocket>
#include <QTimer>
#include <QUrlQuery>
#include <QXmlStreamReader>
namespace auxdata {
static const QString root = "https://s1-orbits.s3.amazonaws.com/";
static constexpr int limit = 16 * 1024 * 1024;
OrbitManager::OrbitManager(QObject *p) : QObject(p) { qRegisterMetaType<Result>(); }
OrbitManager::~OrbitManager() {
    if (active)
        active->disconnect(this);
}
void OrbitManager::complete(Result r) {
    running = false;
    emit finished(r);
}
void OrbitManager::cancel() {
    if (!running)
        return;
    if (active) {
        active->disconnect(this);
        active->abort();
        active->deleteLater();
        active = nullptr;
    }
    Result r;
    r.message = "已取消";
    complete(r);
}
void OrbitManager::resolve(const Request &r) {
    if (running)
        return;
    running = true;
    job = r;
    lastError.clear();
    if (!r.scene.valid() || r.cache.trimmed().isEmpty() || r.margin < 0 || r.margin > 3600) {
        Result o;
        o.message = "请检查采集时间、卫星和缓存目录";
        complete(o);
        return;
    }
    stage(job.resOnly ? "RESORB" : "POEORB");
}
void OrbitManager::stage(QString t) {
    type = t;
    keys.clear();
    prefixes.clear();
    if (job.mode != Mode::SearchOnly) {
        QStringList dirs = job.localFolders;
        dirs.prepend(QDir(job.cache).filePath(type));
        dirs.removeDuplicates();
        for (const auto &folder : dirs) {
            QDir dir(folder);
            emit log("检查 " + dir.absolutePath());
            for (auto name : dir.entryList(QDir::Files, QDir::Name | QDir::Reversed)) {
                if (!covers(name, type, job))
                    continue;
                QFile f(dir.filePath(name));
                if (!f.open(QIODevice::ReadOnly) || f.size() > limit)
                    continue;
                const auto bytes = f.readAll();
                auto o = inspect(bytes, name, job);
                if (o.success) {
                    o.source = "本地";
                    o.path = f.fileName();
                    // Import only the already verified bytes. A concurrent or conflicting
                    // cache entry must never be replaced by the import.
                    QDir cache(QDir(job.cache).filePath(type));
                    const QString target = cache.absoluteFilePath(name);
                    if (QFileInfo(target) != QFileInfo(f)) {
                        QTemporaryFile tmp(cache.absoluteFilePath(".import-XXXXXX"));
                        if (cache.mkpath(".") && tmp.open() && tmp.write(bytes) == bytes.size()
                            && tmp.flush() && tmp.rename(target)) {
                            tmp.setAutoRemove(false);
                            o.path = target;
                            emit log("已归集轨道 " + f.fileName() + " → " + target);
                        } else {
                            emit log("归集失败或同名文件已存在，继续使用 " + f.fileName());
                        }
                    }
                    complete(o);
                    return;
                }
                emit log(name + " " + o.message);
                lastError = o.message;
            }
        }
    }
    if (job.mode != Mode::LocalOnly) {
        // ASF keys are partitioned by production date, not the acquisition date.
        QDate day = job.scene.start.toUTC().date();
        auto add = [&](QDate d, QString fmt) {
            QString p = "AUX_" + type + "/" + job.scene.mission + "_OPER_AUX_" + type + "_OPOD_" +
                        d.toString(fmt);
            if (!prefixes.contains(p))
                prefixes.enqueue(p);
        };
        if (t == "POEORB") {
            for (int offset : {20, 0, 40, 60})
                add(day.addDays(offset), "yyyyMM");
            if (day.year() < 2021) {
                add(QDate(2021, 3, 1), "yyyyMM");
                add(QDate(2021, 2, 1), "yyyyMM");
            }
        } else
            for (int i : {0, 1, -1})
                add(day.addDays(i), "yyyyMMdd");
    }
    list();
}
void OrbitManager::list() {
    if (prefixes.isEmpty()) {
        if (type == "POEORB" && job.allowRes) {
            emit log("精密轨道不可用，尝试 RESORB");
            stage("RESORB");
            return;
        }
        Result r;
        r.message = lastError.isEmpty() ? "未找到覆盖采集时段的轨道" : lastError;
        complete(r);
        return;
    }
    auto p = prefixes.dequeue();
    get(root + "?list-type=2&prefix=" + p, [this, p](QByteArray bytes) {
        QXmlStreamReader xml(bytes);
        QStringList names;
        bool valid = false;
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == "ListBucketResult")
                valid = true;
            if (xml.name() == "Key") {
                QString key = xml.readElementText();
                if (key.startsWith(p) && covers(key.section('/', 1), type, job))
                    names.append(key);
            }
        }
        if (!bytes.isEmpty() && (!valid || xml.hasError())) {
            lastError = "ASF 目录响应无效";
            emit log(lastError);
        } else {
            names.sort();
            while (!names.isEmpty())
                keys.enqueue(names.takeLast());
        }
        download();
    });
}
void OrbitManager::download() {
    if (keys.isEmpty()) {
        list();
        return;
    }
    QString key = keys.dequeue(), name = key.section('/', 1);
    if (job.mode == Mode::SearchOnly) {
        Result o;
        o.message = "已找到候选，尚未下载校验";
        o.type = type;
        o.source = "ASF";
        o.file = name;
        o.path = root + key;
        complete(o);
        return;
    }
    get(root + key, [this, name](QByteArray bytes) {
        if (bytes.isEmpty()) {
            download();
            return;
        }
        auto o = inspect(bytes, name, job);
        if (!o.success) {
            lastError = o.message;
            emit log(lastError);
            download();
            return;
        }
        auto dir = QDir(job.cache).filePath(type);
        o.source = "ASF";
        o.path = QDir(dir).filePath(name);
        QSaveFile f(o.path);
        if (!QDir().mkpath(dir) || !f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
            !f.commit()) {
            o.success = false;
            o.message = "无法写入缓存 " + o.path + " " + f.errorString();
        }
        complete(o);
    });
}
void OrbitManager::get(QString url, std::function<void(QByteArray)> done, int retries) {
    emit log(url);
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    req.setRawHeader("User-Agent", "Qt-InSAR-S1OrbitTest/1.0");
    QUrl proxy(qEnvironmentVariable("HTTPS_PROXY"));
    if (proxy.scheme() == "http" && !proxy.host().isEmpty())
        network.setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, proxy.host(), proxy.port(8080)));
    else if (QNetworkProxy::applicationProxy().type() == QNetworkProxy::DefaultProxy) {
        auto proxies = QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(req.url()));
        if (!proxies.isEmpty())
            network.setProxy(proxies.first());
    }
    auto reply = active = network.get(req);
    reply->setReadBufferSize(limit + 1);
    connect(reply, &QNetworkReply::downloadProgress, this, &OrbitManager::progress);
    connect(reply, &QIODevice::readyRead, reply, [reply]() {
        if (reply->bytesAvailable() > limit)
            reply->abort();
    });
    QTimer::singleShot(45000, reply, [reply]() {
        if (reply->isRunning()) {
            reply->setProperty("timeout", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, url, done, retries]() {
        active = nullptr;
        reply->deleteLater();
        int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || status != 200 || reply->bytesAvailable() <= 0 ||
            reply->bytesAvailable() > limit) {
            lastError =
                QString("HTTP %1  ").arg(status) +
                (reply->property("timeout").toBool() ? QString("请求超时") : reply->errorString());
            emit log(lastError);
            if (retries && (status == 0 || status >= 500)) {
                get(url, done, retries - 1);
                return;
            }
            if (status == 0 || status == 403 || status == 429 || status >= 500) {
                Result failure;
                failure.message = lastError;
                complete(failure);
                return;
            }
            done({});
            return;
        }
        done(reply->readAll());
    });
}
} // namespace auxdata
