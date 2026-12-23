#pragma once
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQueue>
#include <functional>
namespace auxdata {
struct Scene {
    QString mission, mode, relative;
    QDateTime start, stop;
    bool valid() const;
};
Scene readManifest(const QByteArray &xml);
enum class Mode { Automatic, LocalOnly, SearchOnly };
struct Request {
    Scene scene;
    QString cache;
    Mode mode = Mode::Automatic;
    bool allowRes = false;
    bool resOnly = false;
    QStringList localFolders;
    int margin = 60;
};
struct Sample {
    QDateTime utc;
    double x, y, z, vx, vy, vz;
};
struct Result {
    QVector<Sample> arc;
    bool success = false;
    QString type, file, path, source, message, sha256;
    QDateTime begin, end;
    int states = 0;
};
Result inspect(const QByteArray &data, const QString &file, const Request &request);
bool covers(const QString &name, const QString &type, const Request &request);
class OrbitManager final : public QObject {
    Q_OBJECT
  public:
    explicit OrbitManager(QObject *parent = nullptr);
    ~OrbitManager() override;
    void resolve(const Request &);
    void cancel();
  signals:
    void log(const QString &line);
    void progress(qint64 bytes, qint64 total);
    void finished(const auxdata::Result &result);

  private:
    QNetworkAccessManager network;
    QNetworkReply *active = nullptr;
    Request job;
    bool running = false;
    QString type, lastError;
    QQueue<QString> prefixes, keys;
    void stage(QString);
    void list();
    void download();
    void get(QString url, std::function<void(QByteArray)> done, int retries = 1);
    void complete(Result);
};
} // namespace auxdata
Q_DECLARE_METATYPE(auxdata::Result)
