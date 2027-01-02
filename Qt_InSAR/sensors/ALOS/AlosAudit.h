#pragma once
#include "io/CEOS/AlosCeos.h"
#include "sensors/ALOS/AlosGeometry.h"
#include <QSet>
namespace alosaudit {
inline QJsonObject check(QString catalog, QString folder,
                         std::atomic_bool &stop,
                         std::function<void(int)> progress = {}) {
  QFile csv(catalog);
  if (!csv.open(QIODevice::ReadOnly)) {
    throw std::runtime_error("无法读取七景清单");
  }
  QDir dir(folder);

  csv.readLine();
  QSet<QString> ids;
  QJsonArray results;
  int passed = 0, missing = 0;
  while (!csv.atEnd()) {
    if (stop.load())
      throw std::runtime_error("已取消");
    if (results.size() >= 7)
      throw std::runtime_error("仅支持七景清单");
    if (progress)
      progress(results.size() * 100 / 7);
    auto line = QString::fromUtf8(csv.readLine()).trimmed();
    if (line.isEmpty())
      continue;
    auto f = line.split(',');
    if (f.size() < 13 || f[12] != QFileInfo(f[12]).fileName() ||
        ids.contains(f[1]) || !f[12].startsWith(f[1] + "-") ||
        f[11].toLongLong() <= 0) {
      throw std::runtime_error("清单格式不符，请使用随包 ALOS_7.csv");
    }
    ids.insert(f[1]);
    QFileInfo file(dir.filePath(f[12]));
    QJsonObject o{{"case", f[0]},
                  {"expectedId", f[1]},
                  {"expectedBytes", double(f[11].toLongLong())},
                  {"zip", f[12]},
                  {"expectedUTC", f[2]},
                  {"expectedPolarization", f[4]},
                  {"expectedMode", f[3]}};
    if (!file.isFile()) {
      ++missing;
      o["status"] = "missing";
    } else
      try {
        o["bytes"] = double(file.size());
        auto s = alos::inspect(file.absoluteFilePath());
        const QString pol = QStringList(s.images.keys()).join('+');
        o["id"] = s.id;
        o["polarization"] = pol;
        o["mode"] = s.mode;
        o["direction"] = s.direction;
        o["level"] = s.level;
        o["width"] = s.width;
        o["height"] = s.height;
        QJsonArray mismatches;
        auto compare = [&](bool ok, QString key) {
          if (!ok)
            mismatches.append(key);
        };
        compare(file.size() == f[11].toLongLong(), "bytes");
        compare(f[1] == s.id, "id");
        compare(f[3] == s.mode, "mode");
        compare(f[4] == pol, "polarization");
        compare(f[5] == "L" + s.level, "level");
        compare(f[6] == s.direction, "direction");
        auto m = alosgeo::read(s.leader, s.images.first());
        compare(m.width == s.width && m.height == s.height, "dimensions");
        o["firstLineUTC"] = m.json()["firstLineUTC"];
        o["rangeSpacingM"] = m.dr;
        o["PRFHz"] = 1 / m.dt;
        o["orbitStates"] = int(m.orbit.size());
        o["wavelengthM"] = m.wavelength;
        auto utc = QDateTime::fromString(f[2], Qt::ISODate);
        compare(utc.isValid() &&
                    std::abs(utc.toMSecsSinceEpoch() / 1000. - m.t0) < 60,
                "UTC");
        QJsonArray corners;
        double error = 0;
        for (double y : {0., s.height - 1.})
          for (double x : {0., s.width - 1.}) {
            double lon, lat, c, r;
            alosgeo::require(m.ground(x, y, 0, lon, lat) &&
                                 m.radar(lon, lat, 0, c, r),
                             "角点定位失败");
            corners.append(QJsonArray{lon, lat});
            error = std::max(error, std::hypot(x - c, y - r));
          }
        o["cornersLonLatHeight0"] = corners;
        o["maxRoundTripPixels"] = error;
        compare(error < .1, "roundTrip");
        o["mismatch"] = mismatches;
        if (mismatches.isEmpty()) {
          ++passed;
          o["status"] = "ok";
        } else
          o["status"] = "mismatch";
      } catch (const std::exception &e) {
        o["status"] = "error";
        o["error"] = QString::fromUtf8(e.what());
      }
    results.append(o);
  }
  bool ok = passed == 7 && results.size() == 7;
  QJsonObject result{
      {"pass", ok},
      {"passed", passed},
      {"missing", missing},
      {"scenes", results},
      {"scope", "ZIP metadata and zero-Doppler geometry self-consistency only. "
                "No pixel decode or ground truth."}};

  if (results.size() != 7)
    throw std::runtime_error("清单需包含七景");
  return result;
}
} // namespace alosaudit
