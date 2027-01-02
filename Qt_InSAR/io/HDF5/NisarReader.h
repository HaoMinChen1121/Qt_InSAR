#pragma once
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <cmath>
#include <complex>
#include <hdf5.h>
#include <stdexcept>
#include <vector>
namespace nisar68 {
struct Handle {
  hid_t id;
  herr_t (*closeFn)(hid_t);
  Handle(hid_t i, herr_t (*fn)(hid_t)) : id(i), closeFn(fn) {
    if (i < 0)
      throw std::runtime_error("HDF5 open/type error");
  }
  Handle(const Handle &) = delete;
  ~Handle() { closeFn(id); }
  operator hid_t() const { return id; }
};
struct Reader {
  static void require(bool ok, QString p) {
    if (!ok)
      throw std::runtime_error(("HDF5: " + p).toStdString());
  }
  static hid_t open(QString p) {
    require(!QFileInfo(p).fileName().contains("QA_STATS", Qt::CaseInsensitive),
            "请选择主产品");
    Handle options(H5Pcreate(H5P_FILE_ACCESS), H5Pclose);
    require(H5Pset_cache(options, 0, 1009, 16 * 1024 * 1024, .75) >= 0,
            "cache");
    return H5Fopen(p.toUtf8(), H5F_ACC_RDONLY, options);
  }
  Handle file;
  QString root, kind, id;
  Reader(QString p) : file(open(p), H5Fclose) {
    QString band = has("/science/LSAR") ? "LSAR" : "SSAR";
    id = "/science/" + band + "/identification/";
    kind = text(id + "productType");
    root = "/science/" + band + "/" + kind;
    require(!kind.isEmpty() && has(root), root);
  }
  bool has(QString p) {
    htri_t v;
    H5E_BEGIN_TRY { v = H5Lexists(file, p.toUtf8(), H5P_DEFAULT); }
    H5E_END_TRY;
    return v > 0;
  }
  Handle dataset(QString p) {
    require(has(p), p);
    return Handle(H5Dopen2(file, p.toUtf8(), H5P_DEFAULT), H5Dclose);
  }
  static std::vector<hsize_t> dims(hid_t d) {
    Handle s(H5Dget_space(d), H5Sclose);
    int n = H5Sget_simple_extent_ndims(s);
    require(n >= 0 && H5Sget_simple_extent_type(s) != H5S_NULL,
            "invalid dimensions");
    std::vector<hsize_t> v(n);
    if (n)
      H5Sget_simple_extent_dims(s, v.data(), nullptr);
    return v;
  }
  static void one(hid_t d, QString p) {
    Handle s(H5Dget_space(d), H5Sclose);
    require(H5Sget_simple_extent_npoints(s) == 1, p);
  }
  double scalar(QString p) {
    auto d = dataset(p);
    one(d, p);
    double x;
    require(H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, &x) >=
                    0 &&
                std::isfinite(x),
            p);
    return x;
  }
  QString text(QString p) {
    auto d = dataset(p);
    one(d, p);
    Handle t(H5Dget_type(d), H5Tclose);
    if (H5Tget_class(t) != H5T_STRING)
      return QString::number(scalar(p), 'g', 16);
    if (H5Tis_variable_str(t) > 0) {
      char *v = nullptr;
      require(H5Dread(d, t, H5S_ALL, H5S_ALL, H5P_DEFAULT, &v) >= 0, p);
      QString s = QString::fromUtf8(v);
      H5free_memory(v);
      return s.trimmed();
    }
    require(H5Tget_size(t) < 65536, p);
    QByteArray v(int(H5Tget_size(t)) + 1, 0);
    require(H5Dread(d, t, H5S_ALL, H5S_ALL, H5P_DEFAULT, v.data()) >= 0, p);
    return QString::fromUtf8(v.constData()).trimmed();
  }
  std::vector<double> axis(QString p) {
    auto d = dataset(p);
    auto a = dims(d);
    require(a.size() == 1 && a[0] && a[0] <= 10000000, p);
    std::vector<double> v(a[0]);
    require(H5Dread(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                    v.data()) >= 0,
            p);
    return v;
  }
  std::pair<int, int> shape(QString p) {
    auto d = dataset(p);
    auto a = dims(d);
    require(a.size() == 2 && a[0] && a[1] && a[0] <= INT_MAX && a[1] <= INT_MAX,
            p);
    return {int(a[0]), int(a[1])};
  }
  void block(hid_t d, QString p, int x, int y, int w, int h, hid_t type,
             void *buf) {
    auto a = dims(d);
    require(a.size() == 2 && x >= 0 && y >= 0 && hsize_t(x) + w <= a[1] &&
                hsize_t(y) + h <= a[0],
            p);
    hsize_t start[] = {hsize_t(y), hsize_t(x)},
            count[] = {hsize_t(h), hsize_t(w)};
    Handle s(H5Dget_space(d), H5Sclose),
        m(H5Screate_simple(2, count, nullptr), H5Sclose);
    require(H5Sselect_hyperslab(s, H5S_SELECT_SET, start, nullptr, count,
                                nullptr) >= 0 &&
                H5Dread(d, type, m, s, H5P_DEFAULT, buf) >= 0,
            p);
  }
  static size_t length(int w, int h) {
    require(w > 0 && h > 0 && qint64(w) * h <= 16777216, "block size");
    return size_t(w) * h;
  }
  // Preserve all 32 mask bits, particularly subswath digits when bit 24 is set.
  template <class T>
  static void filterFill(hid_t d, QString p, hid_t type, std::vector<T> &v,
                         T invalid) {
    auto replace = [&](T fill) {
      for (auto &value : v)
        if (value == fill)
          value = invalid;
    };
    bool explicitAttribute = false;
    for (auto key : {"_FillValue", "missing_value"}) {
      if (H5Aexists(d, key) <= 0)
        continue;
      explicitAttribute = true;
      Handle attr(H5Aopen(d, key, H5P_DEFAULT), H5Aclose),
          space(H5Aget_space(attr), H5Sclose), at(H5Aget_type(attr), H5Tclose);
      auto count = H5Sget_simple_extent_npoints(space);
      require(count > 0 && count <= 256, p);
      if (H5Tget_class(type) == H5T_COMPOUND &&
          H5Tget_class(at) != H5T_COMPOUND) {
        std::vector<float> f(count);
        require(H5Aread(attr, H5T_NATIVE_FLOAT, f.data()) >= 0, p);
        for (auto x : f)
          replace(T(x));
      } else {
        std::vector<T> f(count);
        require(H5Aread(attr, type, f.data()) >= 0, p);
        for (auto x : f)
          replace(x);
      }
    }
    if (!explicitAttribute) {
      Handle props(H5Dget_create_plist(d), H5Pclose);
      H5D_fill_value_t status;
      require(H5Pfill_value_defined(props, &status) >= 0, p);
      if (status == H5D_FILL_VALUE_USER_DEFINED) {
        T fill{};
        require(H5Pget_fill_value(props, type, &fill) >= 0, p);
        replace(fill);
      }
    }
  }
  std::vector<quint32> readMask(QString p, int x, int y, int w, int h) {
    auto d = dataset(p);
    Handle type(H5Dget_type(d), H5Tclose);
    require(H5Tget_class(type) == H5T_INTEGER && H5Tget_size(type) <= 4, p);
    std::vector<quint32> v(length(w, h));
    block(d, p, x, y, w, h, H5T_NATIVE_UINT32, v.data());
    filterFill(d, p, H5T_NATIVE_UINT32, v, quint32(0xffffffffu));
    return v;
  }
  std::vector<float> read(QString p, int x, int y, int w, int h) {
    auto d = dataset(p);
    std::vector<float> v(length(w, h));
    block(d, p, x, y, w, h, H5T_NATIVE_FLOAT, v.data());
    filterFill(d, p, H5T_NATIVE_FLOAT, v, float(NAN));
    return v;
  }
  std::vector<std::complex<float>> complexData(QString p, int x, int y, int w,
                                               int h) {
    auto d = dataset(p);
    Handle t(H5Dget_type(d), H5Tclose),
        m(H5Tcreate(H5T_COMPOUND, sizeof(std::complex<float>)), H5Tclose);
    require(H5Tget_class(t) == H5T_COMPOUND && H5Tget_nmembers(t) == 2, p);
    bool shortNames = H5Tget_member_index(t, "r") >= 0;
    auto re = shortNames ? "r" : "real", im = shortNames ? "i" : "imag";
    require(H5Tget_member_index(t, re) >= 0 &&
                H5Tget_member_index(t, im) >= 0 &&
                H5Tinsert(m, re, 0, H5T_NATIVE_FLOAT) >= 0 &&
                H5Tinsert(m, im, sizeof(float), H5T_NATIVE_FLOAT) >= 0,
            p);
    std::vector<std::complex<float>> v(length(w, h));
    block(d, p, x, y, w, h, m, v.data());
    filterFill(d, p, m, v, std::complex<float>(NAN, NAN));
    return v;
  }
  static herr_t visit(hid_t group, const char *name, const H5O_info2_t *info,
                      void *data) {
    if (info->type != H5O_TYPE_DATASET)
      return 0;
    try {
      Handle d(H5Dopen2(group, name, H5P_DEFAULT), H5Dclose),
          t(H5Dget_type(d), H5Tclose);
      QJsonArray dim;
      for (auto n : dims(d))
        dim.append(double(n));
      (*static_cast<QJsonObject *>(data))[QString::fromUtf8(name)] =
          QJsonObject{{"shape", dim},
                      {"bytes", int(H5Tget_size(t))},
                      {"type", int(H5Tget_class(t))}};
      return 0;
    } catch (...) {
      return -1;
    }
  }
  QJsonObject orbitSummary() {
    QString prefix = root + "/metadata/orbit/";
    QJsonObject summary;
    for (QString suffix : {"", "reference/", "secondary/"}) {
      QString base = prefix + suffix;
      if (!has(base + "time"))
        continue;
      auto times = axis(base + "time");
      int n = int(times.size());
      require(n >= 2 && n <= 1000000 &&
                  shape(base + "position") == std::make_pair(n, 3) &&
                  shape(base + "velocity") == std::make_pair(n, 3),
              base + "orbit dimensions");
      for (int i = 0; i < n; ++i)
        require(std::isfinite(times[i]) && (!i || times[i] > times[i - 1]),
                base + "non-monotonic orbit");
      // Hermite interpolation between the central ECEF position/velocity
      // samples.
      int i = (n - 1) / 2;
      double dt = times[i + 1] - times[i];
      QJsonArray pos;
      double p[6], v[6];
      auto load = [&](QString key, double *values) {
        auto d = dataset(base + key);
        block(d, base + key, 0, i, 3, 2, H5T_NATIVE_DOUBLE, values);
      };
      load("position", p);
      load("velocity", v);
      for (int k = 0; k < 3; ++k) {
        double z = .5 * (p[k] + p[k + 3]) + .125 * dt * (v[k] - v[k + 3]);
        require(std::isfinite(z), base + "nonfinite orbit");
        pos.append(z);
      }
      summary[base] = QJsonObject{{"count", n},
                                  {"first", times.front()},
                                  {"last", times.back()},
                                  {"mid_sample_time", times[i] + .5 * dt},
                                  {"mid_ecef_m", pos}};
    }
    return summary;
  }
  QJsonObject inventory() {
    QJsonObject layers, o{{"root", root}};
    for (auto k : {"productType", "trackNumber", "frameNumber",
                   "orbitPassDirection", "lookDirection",
                   "zeroDopplerStartTime", "referenceZeroDopplerStartTime",
                   "secondaryZeroDopplerStartTime", "productVersion"})
      if (has(id + k))
        o[k] = text(id + k);
    require(H5Ovisit3(file, H5_INDEX_NAME, H5_ITER_NATIVE, visit, &layers,
                      H5O_INFO_BASIC) >= 0,
            "inventory");
    o["orbit"] = orbitSummary();
    o["layers"] = layers;
    return o;
  }
};
} // namespace nisar68
