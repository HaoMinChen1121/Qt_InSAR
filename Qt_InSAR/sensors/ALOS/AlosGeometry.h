#pragma once
#include "core/Compute/Compute.h"
// ALOS-1 PALSAR FBS/FBD L1.1, right-looking, zero-Doppler approximation.
// CEOS DSSR + platform-position record + IMG descriptor and first line.
// Field offsets are 0-based per ISCE2 components/isceobj/Sensor/db/alos/*.xml.
// Unverified native Doppler or processor timing biases require GCP validation.
#include "sensors/Sentinel1/TOPS/TopsGeometry.h"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <atomic>
#include <gdal_priv.h>
#include <memory>
#include <ogr_spatialref.h>
#include <stdexcept>
#include <vector>

namespace alosgeo {
using tops::State;
using tops::Vec;
constexpr double rad = 0.017453292519943295, major = 6378137.,
                 e2 = 0.0066943799901413165;
inline void require(bool ok, QString msg) {
  if (!ok)
    throw std::runtime_error(("ALOS-1: " + msg).toUtf8().constData());
}
inline Vec xyz(double lon, double lat, double h) {
  double s = std::sin(lat * rad), c = std::cos(lat * rad),
         N = major / std::sqrt(1 - e2 * s * s);
  return {(N + h) * c * std::cos(lon * rad), (N + h) * c * std::sin(lon * rad),
          (N * (1 - e2) + h) * s};
}
struct Model {
  int width = 0, height = 0;
  double t0 = 0, dt = 0, r0 = 0, dr = 0, wavelength = 0, orbitStart = 0,
         orbitStep = 0;
  std::vector<State> orbit;
  QString frame;
  void validate() const {
    require(width > 0 && height > 0 && width <= 1000000 && height <= 1000000 &&
                t0 > 0 && dt > 0.00005 && dt < .01 && dr > 1 && dr < 100 &&
                r0 > 500000 && r0 < 2000000 && wavelength > .2 &&
                wavelength < .3,
            "影像采样或时间参数异常");
    require(orbit.size() >= 2 && orbit.size() <= 1024 && orbitStep > 0 &&
                orbitStep <= 120 && orbitStart <= t0 &&
                t0 + (height - 1) * dt <=
                    orbitStart + (orbit.size() - 1) * orbitStep,
            "轨道未覆盖成像时间，禁止外推");
    for (size_t i = 0; i < orbit.size(); i++) {
      const auto &s = orbit[i];
      require(s.pos.norm() > 6700000 && s.pos.norm() < 7500000 &&
                  s.vel.norm() > 6000 && s.vel.norm() < 9000,
              "轨道位置或速度单位异常");
      if (i) {
        const auto &a = orbit[i - 1];
        require(
            ((s.pos - a.pos) * (1 / orbitStep) - (a.vel + s.vel) * .5).norm() <
                30,
            "轨道位置与速度不一致");
      }
    }
  }
  // Relative seconds avoid Unix-epoch precision loss in inverse projection.
  bool at(double seconds, State &out) const {
    const double u = (t0 - orbitStart + seconds) / orbitStep;
    const int n = int(orbit.size());
    if (n < 2 || !(u >= 0 && u <= n - 1))
      return false;
    const int k = std::min(int(u), n - 2);
    if (n < 4)
      out = tops::hermite(orbit[k], orbit[k + 1], orbitStep, u - k);
    else {
      // Four-node Hermite basis including analytic first derivatives.
      const int first = std::clamp(k - 1, 0, n - 4);
      Vec p{}, v{};
      for (int a = first; a < first + 4; ++a) {
        double L = 1, D = 0, B = 0;
        for (int b = first; b < first + 4; ++b)
          if (a != b) {
            D = (D * (u - b) + L) / (a - b);
            L *= (u - b) / (a - b);
            B += 1. / (a - b);
          }
        double x = u - a;
        auto st = orbit[a];
        Vec slope = st.vel * orbitStep - st.pos * (2 * B),
            t = st.pos + slope * x;
        p = p + t * (L * L);
        v = v + slope * (L * L) + t * (2 * L * D);
      }
      out = {p, v * (1 / orbitStep)};
    }
    return true;
  }
  bool ground(double col, double row, double h, double &lon,
              double &lat) const {
    State s;
    Vec p;
    if (!at(row * dt, s) || !tops::ground(s, r0 + col * dr, h, p))
      return false;
    // Refine the expanded-ellipsoid seed on the exact geodetic height
    // surface. The tangent lies in both the range sphere and Doppler plane.
    for (int iteration = 0; iteration < 4; iteration++) {
      lon = std::atan2(p.y, p.x) / rad;
      double rho = std::hypot(p.x, p.y), phi = std::atan2(p.z, rho * (1 - e2));
      for (int k = 0; k < 5; ++k) {
        double t = std::sin(phi);
        phi = std::atan2(p.z + major * e2 * t / std::sqrt(1 - e2 * t * t), rho);
      }
      lat = phi / rad;
      const Vec target = xyz(lon, lat, h);
      if ((target - p).norm() < 1e-5)
        return true;
      Vec look = p - s.pos, tangent = s.vel.cross(look);
      Vec up{std::cos(phi) * std::cos(lon * rad),
             std::cos(phi) * std::sin(lon * rad), std::sin(phi)};
      double deriv = tangent.dot(up);
      if (!(std::abs(deriv) > 1e-8))
        return false;
      look = look + tangent * ((target - p).dot(up) / deriv);
      p = s.pos + look * ((r0 + col * dr) / look.norm());
    }
    return false;
  }
  bool radar(double lon, double lat, double h, double &col, double &row) const {
    if (!(std::abs(lat) <= 90 && std::abs(lon) <= 180 && std::abs(h) < 20000))
      return false;
    Vec p = xyz(lon, lat, h);
    double t = .5 * (height - 1) * dt;
    for (int k = 0; k < 15; ++k) {
      State s;
      if (!at(t, s))
        return false;
      auto los = p - s.pos;
      double delta = los.dot(s.vel) / s.vel.dot(s.vel);
      if (std::abs(delta) < 1e-8) {
        if (los.dot(s.vel.cross(s.pos)) <= 0)
          return false;
        row = t / dt;
        col = (los.norm() - r0) / dr;
        return std::isfinite(col) && std::isfinite(row);
      }
      t += delta;
    }
    return false;
  }
  QJsonObject json() const {
    QJsonArray states;
    for (auto s : orbit)
      states.append(
          QJsonArray{s.pos.x, s.pos.y, s.pos.z, s.vel.x, s.vel.y, s.vel.z});
    return {
        {"width", width},
        {"height", height},
        {"t0", t0},
        {"dt", dt},
        {"r0", r0},
        {"dr", dr},
        {"wavelength", wavelength},
        {"orbitStart", orbitStart},
        {"orbitStep", orbitStep},
        {"frame", frame},
        {"orbit", states},
        {"geometry", "right-looking zero-Doppler approximation"},
        {"units", "UTC Unix seconds; ECEF m and m/s; range and wavelength m"},
        {"firstLineUTC",
         QDateTime::fromMSecsSinceEpoch(qRound64(t0 * 1000), Qt::UTC)
             .toString(Qt::ISODateWithMs)}};
  }
};

inline Model fromJson(const QJsonObject &o) {
  Model m;
  m.width = o["width"].toInt();
  m.height = o["height"].toInt();
  m.t0 = o["t0"].toDouble();
  m.dt = o["dt"].toDouble();
  m.dr = o["dr"].toDouble();
  m.r0 = o["r0"].toDouble();
  m.wavelength = o["wavelength"].toDouble();
  m.orbitStart = o["orbitStart"].toDouble();
  m.orbitStep = o["orbitStep"].toDouble();
  m.frame = o["frame"].toString();
  for (auto item : o["orbit"].toArray()) {
    auto a = item.toArray();
    require(a.size() == 6, "轨道向量长度错误");
    for (auto v : a)
      require(v.isDouble(), "轨道向量值错误");
    m.orbit.push_back({{a[0].toDouble(), a[1].toDouble(), a[2].toDouble()},
                       {a[3].toDouble(), a[4].toDouble(), a[5].toDouble()}});
  }
  m.validate();
  return m;
}

struct Input {
  std::unique_ptr<VSILFILE, decltype(&VSIFCloseL)> f;
  explicit Input(const QString &path)
      : f(VSIFOpenL(path.toUtf8().constData(), "rb"), VSIFCloseL) {
    require(bool(f), "无法读取 " + path);
  }
  QByteArray bytes(int count) {
    require(count >= 0 && count <= 1024 * 1024, "记录长度异常");
    QByteArray data(count, 0);
    require(VSIFReadL(data.data(), 1, count, f.get()) == size_t(count),
            "CEOS 记录截断");
    return data;
  }
  static quint32 u32(const QByteArray &b, int offset) {
    require(offset >= 0 && offset + 4 <= b.size(), "行头缺失");
    return qFromBigEndian<quint32>(b.constData() + offset);
  }
  QByteArray record() {
    auto h = bytes(12);
    auto len = u32(h, 8);
    require(len >= 12 && len <= 1024 * 1024, "CEOS 记录长度错误");
    return h + bytes(int(len) - 12);
  }
};
inline double number(const QByteArray &b, int off, int count) {
  bool ok = false;
  auto s = b.mid(off, count).trimmed().toUpper().replace('D', 'E');
  double v = s.toDouble(&ok);
  require(off + count <= b.size() && ok && std::isfinite(v),
          "CEOS 数值字段异常，记录偏移 " + QString::number(off));
  return v;
}
inline int integer(const QByteArray &b, int off, int count) {
  bool ok = false;
  int v = b.mid(off, count).trimmed().toInt(&ok);
  require(ok && off + count <= b.size(),
          "CEOS 整数字段异常，记录偏移 " + QString::number(off));
  return v;
}
inline double epoch(QDate day, double seconds) {
  require(day.isValid() && day.year() >= 2006 && day.year() <= 2011 &&
              seconds >= 0 && seconds < 86400,
          "无效 ALOS-1 UTC 时间");
  return QDateTime(day, QTime(0, 0), Qt::UTC).toMSecsSinceEpoch() / 1000. +
         seconds;
}
inline Model read(const QString &leader, const QString &image) {
  Input led(leader), img(image);
  led.record();
  auto d = led.record(), pp = led.record(), desc = img.record(),
       line = img.bytes(120);
  Model m;
  m.wavelength = number(d, 500, 16);
  m.dr = 299792458. / (2e6 * number(d, 710, 16));
  m.dt = 1000. / number(d, 934, 16);
  m.width = integer(desc, 280, 8) / 8;
  m.height = integer(desc, 236, 8);
  require(integer(desc, 224, 4) == 8 && integer(desc, 280, 8) % 8 == 0,
          "需要 L1.1 复数影像");
  const int year = int(Input::u32(line, 36)), doy = int(Input::u32(line, 40));
  require(doy > 0 && doy <= QDate(year, 1, 1).daysInYear(), "影像年积日错误");
  m.t0 =
      epoch(QDate(year, 1, 1).addDays(doy - 1), Input::u32(line, 44) / 1000.);
  m.r0 = Input::u32(line, 116);
  const int n = integer(pp, 140, 4);
  require(n >= 2 && n <= 1024 && pp.size() >= 386 + 132 * n,
          "平台位置记录缺失");
  m.orbitStart = epoch(
      QDate(integer(pp, 144, 4), integer(pp, 148, 4), integer(pp, 152, 4)),
      number(pp, 160, 22));
  m.orbitStep = number(pp, 182, 22);
  m.frame = QString::fromLatin1(pp.mid(204, 64)).trimmed().toUpper();
  require(m.frame.contains("FIXED") || m.frame.contains("ECR") ||
              m.frame.contains("ECEF"),
          "仅支持地固系轨道 " + m.frame);
  for (int j = 0; j < n; ++j) {
    auto val = [&](int i) { return number(pp, 386 + j * 132 + i * 22, 22); };
    Vec velocity{val(3), val(4), val(5)};
    if (velocity.norm() > 6e6 && velocity.norm() < 9e6)
      velocity = velocity * .001;
    m.orbit.push_back({{val(0), val(1), val(2)}, velocity});
  }
  m.validate();
  return m;
}
} // namespace alosgeo

namespace alosgeo {
// Output on DEM pixel centres, retaining phase discontinuities and nodata.
// No vertical datum correction. Supply ellipsoidal heights in metres.
inline QJsonObject geocode(const Model &m, const QString &phaseTif,
                           const QString &demTif, const QString &outTif,
                           int colOffset = 0, int rowOffset = 0,
                           int colLooks = 1, int rowLooks = 1,
                           std::atomic_bool *cancel = nullptr,
                           const QStringList &quality = {}) {
  m.validate();
  auto check = [&]() { require(!cancel || !cancel->load(), "地理编码已取消"); };
  check();
  require(!outTif.isEmpty() && !QFile::exists(outTif),
          "请指定新的地理编码文件名");
  using DS = std::unique_ptr<GDALDataset, decltype(&GDALClose)>;
  auto open = [](const QString &path) {
    DS ds(static_cast<GDALDataset *>(
              GDALOpen(path.toUtf8().constData(), GA_ReadOnly)),
          GDALClose);
    require(ds && ds->GetRasterCount() >= 1, "无法读取 " + path);
    return ds;
  };
  auto phase = open(phaseTif), dem = open(demTif);
  int w = dem->GetRasterXSize(), h = dem->GetRasterYSize();
  int pw = phase->GetRasterXSize(), ph = phase->GetRasterYSize();
  require(colOffset >= 0 && rowOffset >= 0 && colLooks > 0 && rowLooks > 0 &&
              qint64(pw) * colLooks + colOffset <= m.width &&
              qint64(ph) * rowLooks + rowOffset <= m.height,
          "解缠影像尺寸与原始影像窗口不一致");
  double gt[6];
  OGRSpatialReference src, dst;
  require(dem->GetGeoTransform(gt) == CE_None &&
              src.importFromWkt(dem->GetProjectionRef()) == OGRERR_NONE &&
              !src.IsCompound() &&
              dst.SetWellKnownGeogCS("WGS84") == OGRERR_NONE,
          "请提供二维坐标系、WGS84 椭球高 DEM");
  src.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  dst.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
  std::unique_ptr<OGRCoordinateTransformation,
                  decltype(&OCTDestroyCoordinateTransformation)>
      tx(OGRCreateCoordinateTransformation(&src, &dst),
         OCTDestroyCoordinateTransformation);
  require(bool(tx), "DEM 坐标转换失败");
  QTemporaryDir dir(QFileInfo(outTif).absolutePath() + "/.alos-XXXXXX");
  require(dir.isValid(), "无法创建地理编码临时目录");
  QString temp = dir.filePath("geo.tif");
  auto driver = GetGDALDriverManager()->GetDriverByName("GTiff");
  require(driver, "缺少 GTiff 驱动");
  DS result(
      driver->Create(temp.toUtf8().constData(), w, h, 1, GDT_Float32, nullptr),
      GDALClose);
  const float fill = -9999.f;
  require(result && result->SetGeoTransform(gt) == CE_None &&
              result->SetProjection(dem->GetProjectionRef()) == CE_None &&
              result->GetRasterBand(1)->SetNoDataValue(fill) == CE_None,
          "输出栅格创建失败");
  // Reuse exactly the same radar samples. Never interpolate labels or masks.
  std::vector<DS> sources, outputs;
  std::vector<std::vector<quint32>> codes;
  QStringList names;
  if (!quality.isEmpty()) {
    const QString suffix = "_unw_phase_geo.tif";
    require(quality.size() == 3 && outTif.endsWith(suffix), "缺少地图质量层");
    QStringList roles{"mask", "reliability", "conncomp"};
    for (int k = 0; k < 3; ++k) {
      auto srcBand = open(quality[k]);
      require(srcBand->GetRasterXSize() == pw && srcBand->GetRasterYSize() == ph,
              "质量层与相位尺寸不一致");
      QString name = outTif.left(outTif.size()-suffix.size()) + "_" + roles[k] + "_geo.tif";
      require(!QFile::exists(name), "质量层已存在");
      QString tmp = dir.filePath(QFileInfo(name).fileName());
      DS geo(driver->Create(tmp.toUtf8(), w, h, 1, k==2 ? GDT_UInt32 : GDT_Byte, nullptr), GDALClose);
      require(geo && geo->SetGeoTransform(gt)==CE_None &&
              geo->SetProjection(dem->GetProjectionRef())==CE_None &&
              geo->GetRasterBand(1)->SetNoDataValue(0)==CE_None,"无法创建质量层");
      sources.push_back(std::move(srcBand));
      outputs.push_back(std::move(geo));
      codes.emplace_back(w);
      names.append(name);
    }
  }
  auto p = phase->GetRasterBand(1), d = dem->GetRasterBand(1);
  int hasP, hasD;
  double pn = p->GetNoDataValue(&hasP), dn = d->GetNoDataValue(&hasD);
  double scale = d->GetScale(), offset = d->GetOffset();
  qint64 valid = 0;
  std::vector<double> x(w), y(w), z(w);
  std::vector<int> ok(w);
  const auto cfg = compute::policy();
  int threads = cfg.budget(cfg.geo);
  std::vector<double> cols(w), rows(w);
  std::vector<float> row(w);
  std::vector<unsigned char> mask(w);
  for (int j = 0; j < h; ++j) {
    check();
    require(d->RasterIO(GF_Read, 0, j, w, 1, z.data(), w, 1, GDT_Float64, 0,
                        0) == CE_None &&
                d->GetMaskBand()->RasterIO(GF_Read, 0, j, w, 1, mask.data(), w,
                                           1, GDT_Byte, 0, 0) == CE_None,
            "读取 DEM 失败");
    for (int i = 0; i < w; ++i) {
      x[i] = gt[0] + (i + .5) * gt[1] + (j + .5) * gt[2];
      y[i] = gt[3] + (i + .5) * gt[4] + (j + .5) * gt[5];
    }
    tx->Transform(w, x.data(), y.data(), nullptr, ok.data());
    std::fill(row.begin(), row.end(), fill);
    for (auto &line : codes) std::fill(line.begin(), line.end(), 0);
    compute::ranges(w, threads, [&](int begin, int end) {
      for (int i = begin; i < end; ++i) {
        double &c = cols[i], &r = rows[i];
        if (!ok[i] || !mask[i] || (hasD && z[i] == dn) ||
            !m.radar(x[i], y[i], z[i] * scale + offset, c, r)) {
          ok[i] = 0;
          continue;
        }
        c = (c - colOffset + .5) / colLooks;
        r = (r - rowOffset + .5) / rowLooks;
      }
    });
    for (int i = 0; i < w; i++) {
      if (!ok[i])
        continue;
      double c = cols[i], r = rows[i];
      if (c < 0 || c >= pw || r < 0 || r >= ph)
        continue;
      float value;
      require(p->RasterIO(GF_Read, int(c), int(r), 1, 1, &value, 1, 1,
                          GDT_Float32, 0, 0) == CE_None,
              "读取解缠相位失败");
      if (std::isfinite(value) && (!hasP || value != float(pn)) &&
          value != fill) {
        for (size_t k = 0; k < sources.size(); ++k)
          require(sources[k]->GetRasterBand(1)->RasterIO(GF_Read, int(c), int(r), 1, 1,
                    &codes[k][i], 1, 1, GDT_UInt32, 0, 0)==CE_None, "读取质量层失败");
        row[i] = value;
        ++valid;
      }
    }
    for (size_t k = 0; k < outputs.size(); ++k)
      require(outputs[k]->GetRasterBand(1)->RasterIO(GF_Write, 0, j, w, 1, codes[k].data(),
               w, 1, GDT_UInt32, 0, 0)==CE_None, "写入质量层失败");
    require(result->GetRasterBand(1)->RasterIO(GF_Write, 0, j, w, 1, row.data(),
                                               w, 1, GDT_Float32, 0,
                                               0) == CE_None,
            "写入地理编码结果失败");
  }
  require(valid > 0, "DEM 与有效解缠区域不相交");
  CPLErrorReset();
  outputs.clear();
  result.reset();
  check();
  require(CPLGetLastErrorType() < CE_Failure, "刷新地理编码结果失败");
  // All outputs are inside the caller's private product transaction.
  for (const auto &name : names)
    require(QFile::rename(dir.filePath(QFileInfo(name).fileName()), name), "保存质量层失败");
  require(CPLGetLastErrorType() < CE_Failure && QFile::rename(temp, outTif),
          "保存地理编码结果失败");
  return {{"file", outTif},
          {"DEM", demTif},
          {"phase", phaseTif},
          {"validPixels", double(valid)},
          {"unit", "rad"},
          {"method", "zero Doppler, WGS84 ellipsoid height, nearest phase"}};
}
} // namespace alosgeo
