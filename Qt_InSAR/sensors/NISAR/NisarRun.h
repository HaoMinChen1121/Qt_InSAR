#include "products/ProductDirectory.h"
#pragma once
#include "domain/Polarization.h"
#include "sensors/NISAR/NisarCatalog.h"
#include "sensors/NISAR/NisarCompare.h"
#include "sensors/NISAR/NisarPair.h"
#include "sensors/NISAR/NisarPhysics.h"
#include "sensors/NISAR/NisarProducts.h"
#include "sensors/NISAR/NisarRadarGrid.h"
#include "io/HDF5/NisarReader.h"
#include "sensors/NISAR/NisarReference.h"
#include "sensors/NISAR/NisarRunwCompare.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryDir>
namespace nisar68 {
inline QJsonObject execute(int mode, QString a, QString b, QString dest,
                           QString param, int sign, QString region,
                           QString window, QString demPath = {}) {
  if (mode == 0)
    return Reader(a).inventory();
  QString product, scene;
  if (mode == 1) {
    Reader input(a);
    product = input.kind;
    QStringList dates;
    for (auto key :
         {"referenceZeroDopplerStartTime", "secondaryZeroDopplerStartTime"}) {
      if (input.has(input.id + key)) {
        auto day =
            QDate::fromString(input.text(input.id + key).left(10), Qt::ISODate);
        if (day.isValid())
          dates << day.toString("yyyyMMdd");
      }
    }
    if (dates.size() == 2)
      scene = dates.join("_");
  }
  const bool referenced = mode == 1 && !region.trimmed().isEmpty();
  productdir::Run dir(
      dest, "NISAR",
      referenced  ? QString("07_LOS")
      : mode == 1 ? "00_" + product
      : mode == 3 ? QString("08_COMPARE")
                  : QString("01_RSLC_IFG"),
      a, mode == 1 ? QString() : b,
      mode == 3 ? QString() : param.simplified().section(" ", 0, 1), {}, scene);
  auto check = Reader::require;
  check(dir.isValid(), "输出目录不可写");
  QString out = dir.path();
  QJsonObject result;
  if (mode == 3)
    result = compare(a, b, out);
  else {
    Reader r(a);
    check(r.root.startsWith("/science/LSAR/"), "当前仅处理 LSAR");
    auto fields = param.simplified().toUpper().split(' ');
    check(fields.size() == 3, "请输入 A HH 0.30");
    QString f = fields[0], pol = fields[1];
    check((f == "A" || f == "B") &&
              platform7::nisarProductChannels()
                  .contains(pol),
          "频率或极化错误");
    auto nums = [&](QString val, int count) {
      auto parts = val.simplified().split(' ');
      check(parts.size() == count, "参数个数错误");
      QVector<int> v;
      for (auto t : parts) {
        bool ok;
        int x = t.toInt(&ok);
        check(ok && x >= 0 && x < 100000000, "无效行列参数");
        v << x;
      }
      return v;
    };
    if (mode == 1) {
      bool ok;
      double t = fields[2].toDouble(&ok);
      check(ok, "相干阈值无效");
      ref12::Request request(region);
      check(r.kind != "RIFG" || request.mode == "input",
            "RIFG 仅提供缠绕相位，请清空 LOS 参考区");
      result = products(r, out, f, pol, t, sign, {});
      if (r.kind == "RIFG" || r.kind == "RUNW")
        result["radarGrid"] =
            nisar14::radarGrid(r, f, result["source_phase"].toString());
      result["source"] = r.inventory();
      if (!demPath.isEmpty())
        result["diagnostic_dem"] = demPath;
      result["physics"] = physics(r, f, pol, sign, result);
      ref12::process(result, request, demPath.trimmed());
    } else {
      Reader s(b);
      check(r.kind == "RSLC" && s.root == r.root, "请选择两景 LSAR RSLC");
      for (auto k : {"trackNumber", "frameNumber", "lookDirection",
                     "orbitPassDirection"})
        check(r.text(r.id + k) == s.text(s.id + k), k);
      auto date = [](Reader &d) {
        return QDate::fromString(d.text(d.id + "zeroDopplerStartTime").left(10),
                                 Qt::ISODate);
      };
      check(date(r).isValid() && date(s).isValid() && date(r) < date(s),
            "A 必须早于 B");
      QString base = r.root + "/swaths/frequency" + f + "/";
      for (auto k : {"processedCenterFrequency", "processedRangeBandwidth",
                     "slantRangeSpacing"}) {
        double u = r.scalar(base + k), v = s.scalar(base + k);
        check(u > 0 && std::abs(u - v) <= u * 1e-7, k);
      }
      auto w = nums(window, 3);
      int n = w[2];
      check(n >= 64 && n <= 2048, "窗口边长 64–2048");
      auto load = [&](Reader &d) {
        return d.complexData(base + pol, w[1], w[0], n, n);
      };
      result = pairWindow(load(r), load(s), n, out);
      result["secondary"] = s.inventory();
    }
    if (mode != 1)
      result["source"] = r.inventory();
  }
  result["output"] = out;
  result["A"] = a;
  result["B"] = b;
  result["parameters"] = param;
  result["reference"] = region;
  if (referenced) result["operation"] = "los";
  result["window"] = window;
  if (mode == 1)
    result["qsar"] = QDir(out).absoluteFilePath("nisar.qsar");
  result["version"] = INSAR_VERSION;
  const QString reportPath = out + "/report.json";
  auto saveReport = [&]() {
    QSaveFile report(reportPath);
    auto bytes = QJsonDocument(result).toJson();
    check(report.open(QIODevice::WriteOnly) &&
              report.write(bytes) == bytes.size() && report.commit(),
          "报告保存失败");
  };
  saveReport();
  if (mode == 1) {
    QJsonObject baseline;
    result["qsar"] = catalog(reportPath, &baseline);
    if (!baseline.isEmpty()) {
      result["xj_regression"] = baseline;
      saveReport();
    }
  }
  dir.setAutoRemove(false);
  return result;
}
} // namespace nisar68
