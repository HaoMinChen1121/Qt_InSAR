#pragma once
#include "io/HDF5/NisarReader.h"
#include <QDateTime>
namespace nisar14 {
inline QString axisUnits(hid_t ds) {
  using namespace nisar68;
  if (H5Aexists(ds, "units") <= 0)
    return {};
  Handle att(H5Aopen(ds, "units", H5P_DEFAULT), H5Aclose),
      t(H5Aget_type(att), H5Tclose), space(H5Aget_space(att), H5Sclose);
  Reader::require(H5Sget_simple_extent_npoints(space) == 1 &&
                      H5Tget_class(t) == H5T_STRING,
                  "雷达坐标单位格式异常");
  if (H5Tis_variable_str(t) > 0) {
    char *v = nullptr;
    Reader::require(H5Aread(att, t, &v) >= 0, "单位读取失败");
    QString value = QString::fromUtf8(v);
    H5free_memory(v);
    return value.trimmed();
  }
  Reader::require(H5Tget_size(t) < 65536, "坐标单位长度异常");
  QByteArray bytes(int(H5Tget_size(t)) + 1, 0);
  Reader::require(H5Aread(att, t, bytes.data()) >= 0, "坐标单位读取失败");
  return QString::fromUtf8(bytes.constData()).trimmed();
}
// Only a physically verified regular grid may be used for the comparison.
// A missing coordinate dataset does not prevent opening a phase product.
inline QJsonObject radarGrid(nisar68::Reader &r, QString f, QString phase) {
  using nisar68::Reader;
  QJsonObject grid;
  try {
    auto dim = r.shape(phase);
    QString prefix = r.root + "/swaths/frequency" + f + "/interferogram/";
    for (bool time : {false, true}) {
      QString key = time ? "zeroDopplerTime" : "slantRange",
              path = prefix + key;
      Reader::require(r.has(path), "缺少 " + path);
      auto v = r.axis(path);
      int n = time ? dim.first : dim.second;
      Reader::require(n >= 2 && int(v.size()) == n,
                      "雷达坐标长度不匹配 " + key);
      QString units = axisUnits(r.dataset(path));
      double step = (v.back() - v.front()) / (n - 1);
      Reader::require(std::isfinite(step) && step > 0,
                      "雷达坐标未严格递增 " + key);
      for (int i = 0; i < n; ++i)
        Reader::require(std::abs(v[i] - v.front() - step * i) < step * 1e-4,
                        "雷达坐标非等距 " + key);
      if (time) {
        Reader::require(units.startsWith("seconds since ", Qt::CaseInsensitive),
                        "未知时间基准 " + units);
        auto epoch = units.mid(14).trimmed();
        if (!epoch.endsWith("Z") && !epoch.mid(10).contains('+') &&
            !epoch.mid(10).contains('-'))
          epoch += "Z";
        auto t = QDateTime::fromString(epoch, Qt::ISODate);
        Reader::require(t.isValid(), "无法解析时间基准 " + units);
        grid["epochMs"] = double(t.toMSecsSinceEpoch());
      } else
        Reader::require(
            QStringList{"m", "meter", "meters", "metre", "metres"}.contains(
                units.toLower()),
            "未知斜距单位 " + units);
      grid[key] = QJsonObject{{"origin", v.front()},
                              {"spacing", step},
                              {"count", n},
                              {"units", units}};
    }
    grid["available"] = true;
  } catch (const std::exception &e) {
    grid["available"] = false;
    grid["reason"] = QString::fromUtf8(e.what());
  }
  return grid;
}
} // namespace nisar14
