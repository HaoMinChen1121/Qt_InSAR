#pragma once
#include "core/Utilities/Version.h"
#include "domain/ProcessingStep.h"
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

namespace productdir {
inline QString token(QString s) {
  s = s.toUpper().replace(QRegularExpression("[^A-Z0-9]+"), "_");
  return s.left(64).remove(QRegularExpression("^_+|_+$"));
}
inline QJsonObject read(QString file) {
  QFile f(file);
  if (!QFileInfo(file).isFile() || !f.open(QIODevice::ReadOnly) ||
      f.size() > 16 * 1024 * 1024)
    return {};
  return QJsonDocument::fromJson(f.readAll()).object();
}
inline QJsonObject origin(QString file) {
  if (file.isEmpty())
    return {};
  auto d = QFileInfo(file).absoluteDir();
  for (int i = 0; i < 3; i++) {
    auto o = read(d.filePath("processing.json"));
    if (o["schema"].toString() == "QSAR-directory-1" &&
        d.dirName() == o["directory"].toString() &&
        QFileInfo(d.absolutePath()).dir().dirName() == o["group"].toString())
      return o;
    if (!d.cdUp())
      break;
  }
  return {};
}
inline QString caption(const QDir &dir) {
  const QString name = dir.dirName();
  if (name.contains(QRegularExpression("_v[0-9]{3,}$")))
    return name;
  return name.right(6);
}
inline QString identity(QString file, bool pair = false) {
  if (file.isEmpty())
    return {};
  auto info = QFileInfo(file);
  QString s = info.completeBaseName();
  if (s.compare("manifest", Qt::CaseInsensitive) == 0)
    s = info.dir().dirName();
  if (info.suffix().compare("qsar", Qt::CaseInsensitive) == 0) {
    auto obj = read(file), a = obj["alos"].toObject(),
         n = obj["nisar"].toObject();
    if (a.contains("sceneId"))
      return token(a["sceneId"].toString().mid(6) +
                   (pair && a.contains("secondary")
                        ? "_" + a["secondary"].toString().mid(6)
                        : QString()));
    s = n["referenceZeroDopplerStartTime"].toString() + " " +
        n["secondaryZeroDopplerStartTime"].toString() + " " +
        obj["sourceMaster"].toString() + " " + obj["sourceSlave"].toString() +
        " " + QFileInfo(obj["source"].toString()).completeBaseName() + " " + s;
  }
  auto al = QRegularExpression("ALPSRP(\\d{9})",
                               QRegularExpression::CaseInsensitiveOption)
                .match(s);
  if (al.hasMatch())
    return al.captured(1);
  auto it =
      QRegularExpression("((?:19|20)\\d{2})-?([01]\\d)-?([0-3]\\d)T[0-2]\\d")
          .globalMatch(s);
  QStringList dates;
  while (it.hasNext()) {
    auto m = it.next();
    QString day = m.captured(1) + m.captured(2) + m.captured(3);
    if (!dates.contains(day))
      dates << day;
    if (!pair || dates.size() == 2)
      break;
  }
  if (!dates.isEmpty())
    return dates.join("_");
  return token(info.completeBaseName()).left(24);
}
class Run {
  QString folder;
  bool keep = false;

public:
  Run(const Run &) = delete;
  Run &operator=(const Run &) = delete;
  Run(QString parent, QString sensor, QString step, QString src,
      QString other = {}, QString channel = {}, QString label = {},
      QString scene = {}) {
    if (parent.trimmed().isEmpty())
      return;
    auto prior = origin(src);
    QString group;
    auto secondary = origin(other);
    if (sensor == "S1" && step == "02_IFG" &&
        secondary["stage"].toString() == "01_COREG" &&
        secondary["sensor"].toString() == sensor) {
      group = token(secondary["group"].toString());
      label = channel;
    }
    if (other.isEmpty() && prior["sensor"].toString() == sensor)
      group = token(prior["group"].toString());
    if (group.isEmpty()) {
      QString key =
          scene.isEmpty() ? identity(src, other.isEmpty()) : token(scene);
      if (!other.isEmpty() && scene.isEmpty())
        key += "_" + identity(other);
      group = token(sensor + "_" + key +
                    (channel.isEmpty() ? QString() : "_" + channel));
    }
    QString base = QDir(parent).absolutePath();
    // A default output path inside a source stage must not become a nested
    // product.
    for (auto input : {src, other}) {
      if (input.isEmpty())
        continue;
      auto d = QFileInfo(input).absoluteDir();
      auto record = origin(input);
      if (record.isEmpty())
        continue;
      for (int k = 0; k < 3; k++) {
        if (d.dirName() == record["directory"].toString()) {
          if (base == d.absolutePath() ||
              base == QFileInfo(input).absolutePath()) {
            d.cdUp();
            if (d.dirName() != group)
              d.cdUp();
            base = d.absolutePath();
          }
          break;
        }
        if (!d.cdUp())
          break;
      }
    }
    // An explicitly named stage folder already groups runs by processing step.
    QString stageFolder = QFileInfo(base).fileName().toUpper();
    stageFolder.remove(QRegularExpression("^[0-9]+[_-]"));
    bool flat = (step == "05_UNWRAP" &&
                 QStringList{"UNW", "UNWRAP"}.contains(stageFolder)) ||
                (step == "04_FILTER" &&
                 QStringList{"FIL", "FLT", "FILTER"}.contains(stageFolder));
    if (!flat && QFileInfo(base).fileName() != group)
      base = QDir(base).filePath(group);
    if (group.isEmpty() || QFileInfo(base).isSymLink() || !QDir().mkpath(base))
      return;
    QDir d(base);
    QString stem = token(step + (label.isEmpty() ? QString() : "_" + label));
    if (flat)
      stem = group + (step == "05_UNWRAP" ? "_UNW" : "_FLT") +
             (label.isEmpty() ? "" : "_" + token(label));
    for (int i = 1; i <= 9999; ++i) {
      QString name = stem + QString("_v%1").arg(i, 3, 10, QChar('0'));
      if (!d.mkdir(name)) {
        if (d.exists(name))
          continue;
        return;
      }
      folder = d.absoluteFilePath(name);
      QJsonObject record{
          {"schema", "QSAR-directory-1"},
          {"version", INSAR_VERSION},
          {"sensor", sensor},
          {"group", group},
          {"stage", step},
          {"directory", name},
          {"revision", i},
          {"createdUTC",
           QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
          {"channel", channel},
          {"source", src},
          {"secondary", other}};
      auto op=workflow::describe(step);
      if(!op.code.isEmpty())record["operation"]=op.code;
      QSaveFile f(filePath("processing.json"));
      auto bytes = QJsonDocument(record).toJson();
      if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
          !f.commit()) {
        f.cancelWriting();
        d.rmdir(name);
        folder.clear();
      }
      return;
    }
  }
  ~Run() {
    if (!keep && !folder.isEmpty() && !QFileInfo(folder).isSymLink())
      QDir(folder).removeRecursively();
  }
  bool isValid() const { return !folder.isEmpty(); }
  QString path() const { return folder; }
  QString filePath(QString name) const { return QDir(folder).filePath(name); }
  void setAutoRemove(bool on) { keep = !on; }
};
} // namespace productdir
