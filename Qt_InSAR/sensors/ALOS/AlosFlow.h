#include "products/ProductDirectory.h"
#pragma once
#include "products/Stage.h"
#include "domain/spatial/InheritedGrid.h"
#include "core/Utilities/Version.h"
#include "io/CEOS/AlosCeos.h"
#include "sensors/ALOS/AlosFilter.h"
#include "algorithms/Multilook/AlosLooks.h"
namespace alosflow {
using stage::ensure;
inline double effectiveLooks(int x, int y, QJsonArray lag) {
  if (lag.size() != 2 || x < 1 || y < 1)
    return 0;
  auto count = [](int n, double r) {
    if (!(r >= 0 && r <= 1))
      return 0.;
    double f = 1, p = r;
    for (int k = 1; k < n; k++, p *= r)
      f += 2 * (1. - double(k) / n) * p;
    return std::max(1., n / f);
  };
  return count(x, lag[0].toDouble(-1)) * count(y, lag[1].toDouble(-1));
}
struct Job {
  bool autoLooks = false, qualityBands = false;
  int task = 0, rangeLooks = 1, azLooks = 1;
  QString geoid, basePath;
  QString a, b, parent, dem, pol = "HH";
  QRect roi;
  int componentCost = 300;
  bool terrainSlope = true, multi = true;
  bool strictPower = false;
  bool adaptiveFilter = true, powerCoherence = true;
  int filterGrid = 0; // 0 inherit IFG looks, 1 native, 2 1x5, 3 2x10
  bool manual = false, fullScene = false;
  int radius = 48;
  QPoint seed;
  double height = 0, alpha = .6, threshold = .30, looks = 10;
  int patch = 32, tile = 0, minArea = 100, maxRegions = 4096, halo = 128,
      workers = 16;
};
inline QString local(QString manifest, QString name) {
  ensure(!name.isEmpty() && name == QFileInfo(name).fileName() &&
             !name.contains(':') && !name.contains('\\'),
         "产品成员路径无效");
  QFileInfo f(QFileInfo(manifest).dir(), name);
  ensure(f.isFile() && !f.isSymLink(), "产品成员缺失 " + name);
  return f.absoluteFilePath();
}
inline QJsonObject observation(const QJsonObject &m) {
  if (m["manual"].toBool() || m["dem"].toString().isEmpty()) return {};
  auto a = m["geometry"].toObject();
  auto b = m["secondaryTiming"].toObject();
  auto legacy = m["secondarySource"].toString();
  if (b.isEmpty() && QFileInfo(legacy).isFile()) {
    try {
      auto source = stage::read(legacy);
      auto other = source["alos"].toObject();
      if (source["productType"] == "ALOS1_SLC" && other["sceneId"] == m["secondary"])
        b = other["geometry"].toObject();
    } catch (const std::exception &) { return {}; }
  }
  auto utc = [](QJsonObject g) {
    double sec = g["t0"].toDouble();
    if (!(sec > 0 && sec < 1e10)) return QString();
    return QDateTime::fromMSecsSinceEpoch(qRound64(sec*1000), Qt::UTC).toString(Qt::ISODateWithMs);
  };
  QString master = utc(a), slave = utc(b);
  double w = a["wavelength"].toDouble();
  if (master.isEmpty() || slave.isEmpty() || master == slave || !(w>.2 && w<.3) ||
      std::abs(w-b["wavelength"].toDouble())>1e-6) return {};
  return {{"masterTime",master},{"slaveTime",slave},{"wavelengthM",w},
          {"order","master*conj(slave)"},{"flatEarthRemoved",true},
          {"topographicPhaseRemoved",true}};
}
inline QString member(QString path, QString type, QString pol) {
  for (auto v : stage::read(path)["bands"].toArray()) {
    auto b = v.toObject();
    if (b["polarization"].toString() == pol &&
        b["layerType"].toString() == type)
      return local(path, b[type == "amplitude" ? "iq" : "file"].toString());
  }
  throw std::runtime_error("缺少所选极化或波段，请核对产品阶段");
}
inline QString run(Job j, std::atomic_bool &stop,
                   std::function<void(int)> progress) {
  if (j.task == 6) {
    auto root = stage::read(j.a);
    auto m = root["alos"].toObject();
    ensure(root["productType"].toString() == "ALOS1_IFG" &&
               !m["manual"].toBool() && m["dem"].toString().isEmpty() &&
               !j.dem.isEmpty(),
           "请选择自动配准的常高 IFG 和 DEM");
    member(j.a, "phase", j.pol);
    j.basePath = j.a;
    j.task = 1;
    j.manual = false;
    j.fullScene = false;
    j.a = root["source"].toString();
    j.b = m["secondarySource"].toString();
    j.roi = QRect(m["col"].toInt(), m["row"].toInt(), m["width"].toInt(),
                  m["height"].toInt());
    j.height = m["heightM"].toDouble();
  }
  if (j.task == 1 && !j.dem.isEmpty() && j.basePath.isEmpty()) {
    ensure(!j.manual, "手动模式不支持 DEM");
    Job basic = j;
    basic.dem.clear();
    basic.geoid.clear();
    j.basePath = run(basic, stop, [&](int v) {
      if (progress)
        progress(v / 2);
    });
    j.task = 6;
    j.a = j.basePath;
    try {
      return run(j, stop, [&](int v) {
        if (progress)
          progress(50 + v / 2);
      });
    } catch (const std::exception &e) {
      throw std::runtime_error(QString("基础 IFG 已保存到 %1。差分处理失败，%2")
                                   .arg(j.basePath, QString::fromUtf8(e.what()))
                                   .toUtf8()
                                   .constData());
    }
  }
  ensure(j.task >= 0 && j.task <= 4 && !j.parent.isEmpty() &&
             QDir().mkpath(j.parent),
         "请选择可写输出目录");
  productdir::Run tmp(j.parent, "ALOS1",
                      j.task == 1 && !j.dem.isEmpty()
                          ? QString("02_DIFF_IFG")
                          : QStringList{"00_SLC", "01_COREG_IFG", "04_FILTER",
                                        "05_UNWRAP", "06_GEOCODE"}
                                .at(j.task),
                      j.a, j.task == 1 ? j.b : QString(),
                      j.task ? j.pol : QString());
  ensure(tmp.isValid(), "无法创建成果目录");
  QDir dir(tmp.path());
  QString path = dir.filePath("alos.qsar");
  auto root = j.task == 0 ? QJsonObject{} : stage::read(j.a);
  auto m = root["alos"].toObject();
  QJsonObject report;
  QJsonArray bands;
  QString kind;
  auto add = [&](QString file, QString type, QString label, QString unit,
                 QString iq = QString()) {
    QString name = QFileInfo(file).fileName();
    local(path, name);
    bands.append(QJsonObject{{"file", name},
                             {"layerType", type},
                             {"label", j.pol + " " + label},
                             {"unit", unit},
                             {"polarization", j.pol},
                             {"width", m["width"]},
                             {"height", m["height"]},
                             {"iq", iq}});
  };
  if (j.task == 0) {
    auto s = alos::inspect(j.a);
    kind = "SLC";
    m = {{"sceneId", s.id},  {"level", s.level},
         {"mode", s.mode},   {"direction", s.direction},
         {"width", s.width}, {"height", s.height},
         {"archive", j.a}};
    try {
      m["geometry"] = alosgeo::read(s.leader, s.images.first()).json();
    } catch (const std::exception &e) {
      m["geometryWarning"] = QString::fromUtf8(e.what());
    }
    auto files = alos::cache(s, tmp.path(), progress, &stop);
    for (auto it = files.begin(); it != files.end(); ++it) {
      j.pol = it.key();
      QString iq = QFileInfo(it.value()).fileName();
      QString vrt = dir.filePath("ALOS1_" + j.pol + "_amplitude.vrt");
      QByteArray xml =
          QString(
              R"(<VRTDataset rasterXSize="%1" rasterYSize="%2"><VRTRasterBand dataType="Float32" band="1" subClass="VRTDerivedRasterBand"><PixelFunctionType>mod</PixelFunctionType><SourceTransferType>CFloat32</SourceTransferType><SimpleSource><SourceFilename relativeToVRT="1">%3</SourceFilename><SourceBand>1</SourceBand></SimpleSource></VRTRasterBand></VRTDataset>)")
              .arg(s.width)
              .arg(s.height)
              .arg(iq.toHtmlEscaped())
              .toUtf8();
      QSaveFile f(vrt);
      ensure(f.open(QIODevice::WriteOnly) && f.write(xml) == xml.size() &&
                 f.commit(),
             "写入振幅视图失败");
      add(vrt, "amplitude", "振幅 / I Q", "DN", iq);
    }
  } else {
    QStringList input = {"", "SLC", "IFG", "FILTERED", "UNW"};
    ensure(root["productType"].toString() == "ALOS1_" + input[j.task] &&
               !m.isEmpty(),
           "输入应为 ALOS-1 " + input[j.task] + " 的 alos.qsar");
    if (j.task == 1) {
      kind = "IFG";
      auto other = stage::read(j.b);
      auto n = other["alos"].toObject();
      auto a = m["sceneId"].toString(), b = n["sceneId"].toString();
      ensure(other["productType"].toString() == "ALOS1_SLC" && a != b &&
                 a.right(4) == b.right(4) &&
                 (a.mid(6, 5).toInt() - b.mid(6, 5).toInt()) % 671 == 0 &&
                 m["mode"] == n["mode"] && m["direction"] == n["direction"],
             "请选择不同日期、同轨同帧、同方向同模式的 ALOS-1 SLC");
      int w = m["width"].toInt(), h = m["height"].toInt();
      ensure(w >= 128 && h >= 128 && w <= 1000000 && h <= 1000000,
             "主景尺寸无效");
      if (j.fullScene)
        j.roi = QRect(0, 0, w, h);
      else if (j.roi.isNull()) {
        int x = std::min(w, 2048), y = std::min(h, 2048);
        j.roi = QRect((w - x) / 2, (h - y) / 2, x, y);
      }
      ensure(QRect(0, 0, w, h).contains(j.roi) && j.roi.width() >= 128 &&
                 j.roi.height() >= 128,
             "选区超出主景或边长小于 128");
      alosgeo::Model ref, sec;
      if (!j.manual) {
        ensure(m.contains("geometry") && n.contains("geometry"),
               "缺少有效轨道，请检查 LED 或显式选择仅配准模式");
        ref = alosgeo::fromJson(m["geometry"].toObject());
        sec = alosgeo::fromJson(n["geometry"].toObject());
      } else
        ensure(j.dem.isEmpty(), "仅配准模式不能使用 DEM");
      QJsonObject saved;
      if (!j.basePath.isEmpty()) {
        auto old = stage::read(j.basePath)["alos"].toObject();
        ensure(old["sceneId"].toString() == a &&
                   old["secondary"].toString() == b,
               "基础配准影像不匹配");
        saved =
            stage::read(QFileInfo(j.basePath).dir().filePath("report.json"));
        ensure(saved.contains("residualAffineXY") &&
                   saved["width"].toInt() == j.roi.width() &&
                   saved["height"].toInt() == j.roi.height(),
               "基础配准报告缺失或尺寸不匹配");
        m["baseIFG"] = j.basePath;
      }
      report = alos::pair(member(j.a, "amplitude", j.pol),
                          member(j.b, "amplitude", j.pol), j.roi, tmp.path(),
                          &stop, progress, j.seed, j.radius,
                          j.manual ? nullptr : &ref, j.manual ? nullptr : &sec,
                          j.height, j.dem, j.geoid, saved);
      m["secondary"] = b;
      m["secondarySource"] = j.b;
      if (n["geometry"].isObject()) {
        auto g = n["geometry"].toObject();
        m["secondaryTiming"] = QJsonObject{{"t0", g["t0"]}, {"wavelength", g["wavelength"]}};
      }
      m["manual"] = j.manual;
      m["dem"] = j.dem;
      m["heightM"] = j.height;
      m["width"] = j.roi.width();
      m["height"] = j.roi.height();
      m["col"] = j.roi.x();
      m["row"] = j.roi.y();
    } else {
      auto p = member(j.a, "phase", j.pol);
      if (j.task == 4) {
        ensure(!j.dem.isEmpty() && m.contains("geometry"),
               "地理编码需要轨道模型与椭球高 DEM");
        QString prefix = "ALOS1_" + j.pol + "_";
        path = dir.filePath(prefix + (j.qualityBands ? "unw_phase_geo.tif" : "unwrapped_rad.tif"));
        QStringList sources;
        if (j.qualityBands)
          for (auto type : {"mask","grade","components"})
            sources << member(j.a, type, j.pol);
        report = alosgeo::geocode(
            alosgeo::fromJson(m["geometry"].toObject()), p, j.dem, path,
            m["col"].toInt(), m["row"].toInt(), m["gridRangeLooks"].toInt(1),
            m["gridAzLooks"].toInt(1), &stop, sources);
        report["dem"] = j.dem;
        kind = "GEO";
        if (j.qualityBands) {
          std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
              static_cast<GDALDataset*>(GDALOpen(path.toUtf8(), GA_ReadOnly)), GDALClose);
          auto grid = spatial::inheritedGrid(ds.get(), {});
          auto mapBand = [&](QString suffix, QString type, QString label) {
            auto entry = stage::band(prefix + suffix + "_geo.tif", j.pol, type,
                                    ds->GetRasterXSize(), ds->GetRasterYSize(), bands.isEmpty());
            entry.remove("subSwath");
            entry["unit"] = bands.isEmpty() ? "rad" : "ID";
            entry["label"] = j.pol + " " + label;
            bands.append(entry);
          };
          mapBand("unw_phase","phase","解缠相位");
          mapBand("mask","mask","掩膜");
          mapBand("reliability","grade","可靠等级");
          mapBand("conncomp","components","连通域");
          report["outputGrid"] = grid;
          report["gridSource"] = "demGrid";
          report["sensor"] = "ALOS1";
          auto obs = observation(m);
          report["losReady"] = !obs.isEmpty();
          if (!obs.isEmpty()) report["observation"] = obs;
          ensure(!stop.load(), "已取消");
          stage::publish(dir, "geocoded", "GeocodedPhase", j.a, false, bands, report);
          tmp.setAutoRemove(false);
          return dir.filePath("geocoded.qsar");
        }
      } else {
        auto c = member(j.a, "coherence", j.pol);
        if (j.task == 2) {
          kind = "FILTERED";
          int rx = m["rangeLooks"].toInt(1), ay = m["azLooks"].toInt(1);
          if (j.filterGrid == 1)
            rx = ay = 1;
          if (j.filterGrid == 2) {
            rx = 1;
            ay = 5;
          }
          if (j.filterGrid == 3) {
            rx = 2;
            ay = 10;
          }
          ensure(rx >= 1 && rx <= 32 && ay >= 1 && ay <= 32,
                 "输入多视参数不合法");
          QJsonObject looksQuality;
          std::unique_ptr<QTemporaryDir> work;
          const auto inputDir = QFileInfo(j.a).dir();
          bool power = j.powerCoherence && rx * ay > 1 &&
                       inputDir.exists("master_power.tif") &&
                       inputDir.exists("secondary_power.tif");
          QString masterIq;
          if (j.powerCoherence && rx * ay > 1 && !power &&
              (j.strictPower || !root["source"].toString().isEmpty())) {
            QString path = root["source"].toString();
            ensure(QFileInfo(path).isFile(),
                   "缺少双景功率与主景，请重建干涉图或取消功率归一化");
            auto parent = stage::read(path);
            ensure(parent["productType"] == "ALOS1_SLC" &&
                       !m["sceneId"].toString().isEmpty() &&
                       parent["alos"].toObject()["sceneId"] == m["sceneId"],
                   "主景身份不匹配，请重建干涉图");
            masterIq = member(path, "amplitude", j.pol);
            power = true;
          }
          if (rx * ay > 1) {
            work.reset(
                new QTemporaryDir(alosproc::detail::stagePath(tmp.path())));
            ensure(work->isValid(), "无法创建多视缓存");
            alos::looks(QDir(work->path()), rx, ay, stop,
                        local(j.a, "wrapped_complex.tif"), c, &looksQuality,
                        power, masterIq,
                        QPoint(m["col"].toInt(), m["row"].toInt()),
                        j.terrainSlope, j.threshold);
            if (power && j.terrainSlope)
              ensure(QFile::rename(work->filePath("coherence_raw.tif"),
                                   tmp.filePath("coherence_raw.tif")),
                     "原相干性发布失败");
            p = work->filePath("ml_phase.tif");
            c = work->filePath("ml_coherence.tif");
          }
          m["gridRangeLooks"] = rx;
          m["gridAzLooks"] = ay;
          report = alosproc::filter(p, c, tmp.path(), j.alpha, j.patch, stop,
                                    progress, j.adaptiveFilter, j.threshold,
                                    j.multi);
          if (!looksQuality.isEmpty())
            report["multilookQuality"] = looksQuality;
          m["width"] = report["width"];
          m["height"] = report["height"];
          if (power && rx * ay > 1) {
            auto lag = stage::read(QFileInfo(j.a).dir().filePath(
                "report.json"))["slcCorrelation"]
                           .toArray();
            report["slcCorrelation"] = lag;
            report["estimatedLooks"] = effectiveLooks(3 * rx, 3 * ay, lag);
          }
          report["gridRangeLooks"] = rx;
          report["gridAzLooks"] = ay;
          report["powerSource"] =
              power ? (masterIq.isEmpty() ? "双景功率栅格"
                                          : "主景 IQ 与复数干涉图重建")
                    : (rx * ay > 1 ? "原相干性均值" : "原网格");
          report["localCarrierEnabled"] = j.adaptiveFilter && j.alpha > 0;
          report["powerFallback"] = j.powerCoherence && rx * ay > 1 && !power;
          report["coherenceSource"] =
              power && j.terrainSlope ? "normalized IFG powers, 3x3 with "
                                        "directional 5x5 perimeter slope"
              : power
                  ? "normalized complex IFG / SLC powers, 3x3 multilook cells"
              : rx * ay > 1
                  ? "mean of native 7x7 coherence over valid complex samples"
                  : "native";
          report["phaseSource"] =
              rx * ay > 1 ? "arg(sum(complex IFG)), >=50% support" : "native";
        } else {
          kind = "UNW";
          auto prior =
              stage::read(QFileInfo(j.a).dir().filePath("report.json"));
          double estimate = prior["estimatedLooks"].toDouble();
          bool useEstimate = j.autoLooks && estimate >= 1 && estimate <= 1000;
          report = alosproc::unwrap(p, c, tmp.path(), j.a, j.pol, j.threshold,
                                    useEstimate ? estimate : j.looks, stop,
                                    progress, j.tile, j.halo, j.workers,
                                    j.minArea, j.maxRegions, j.componentCost);

          for (auto key :
               {"estimatedLooks", "slcCorrelation", "filterCandidateScope",
                "adaptiveGoldstein", "spectralSmoothing", "powerFallback",
                "powerSource", "localCarrierEnabled", "filterQuality",
                "multilookQuality", "gridRangeLooks", "gridAzLooks",
                "phaseSource", "coherenceSource", "filterAlpha",
                "filterWindow"})
            if (prior.contains(key))
              report[key] = prior.value(key);
          report["looksSource"] =
              useEstimate   ? "SLC lag-1 separable AR approximation"
              : j.autoLooks ? "manual fallback: no valid lag estimate"
                            : "user NCORRLOOKS, independent of grid decimation";
        }
      }
    }
    if (j.task != 4) {
      add(report["phase"].toString(), "phase",
          j.task == 1 && !j.dem.isEmpty() ? "差分相位"
          : j.task == 3                   ? "解缠相位"
          : j.task == 2                   ? "滤波相位"
                                          : "缠绕相位",
          "rad");
      if (j.task == 3) {
        add(report["components"].toString(), "components", "连通域", "ID");
        add("unw_mask.tif", "mask", "掩膜", "ID");
        add("unw_reliability.tif", "grade", "可靠等级", "ID");
        add("domain_status.tif", "domainStatus", "可靠域来源 1原始 2补充 3排除",
            "ID");
        add("tile_runtime.tif", "runtime", "分块求解耗时", "s");
        add("unw_reason.tif", "reason", "排除原因", "ID");
      } else
        add(report["coherence"].toString(), "coherence", "相干性", "1");
      if (j.task == 2) {
        if (dir.exists("coherence_raw.tif"))
          add("coherence_raw.tif", "rawCoherence", "补偿前相干性", "1");
        if (dir.exists("fine_weight.tif"))
          add("fine_weight.tif", "fineWeight", "细尺度滤波权重", "1");
      }
      if (j.task == 1) {
        add("raw_phase.tif", "raw", "原始干涉相位", "rad");
        if (!j.manual)
          add("flat_phase.tif", "flat", "平地模型相位", "rad");
        add("alos_reason.tif", "reason", "有效性与排除原因", "ID");
        if (!j.dem.isEmpty()) {
          add("terrain_phase.tif", "terrain", "地形模型相位", "rad");
          add("slope_risk.tif", "risk", "地形风险候选", "ID");
          report["baseIFG"] = j.basePath;
        }
        report["geoid"] = j.geoid;
        ensure(j.rangeLooks >= 1 && j.rangeLooks <= 32 && j.azLooks >= 1 &&
                   j.azLooks <= 32,
               "多视参数范围 1–32");
        if (j.rangeLooks * j.azLooks > 1) {
          alos::looks(dir, j.rangeLooks, j.azLooks, stop);
          m["rangeLooks"] = j.rangeLooks;
          m["azLooks"] = j.azLooks;
          add("ml_phase.tif", "multilook", "多视相位", "rad");
          auto ml = bands.last().toObject();
          ml["width"] = j.roi.width() / j.rangeLooks;
          ml["height"] = j.roi.height() / j.azLooks;
          bands.replace(bands.size() - 1, ml);
        }
      }
    }
  }
  ensure(!stop.load(), "已取消");
  m["title"] =
      "ALOS-1 " + kind + " · " + m["sceneId"].toString() +
      (m.contains("secondary") ? " / " + m["secondary"].toString() : QString());
  if (j.task == 1 && !j.dem.isEmpty())
    m["title"] = "D-" + m["title"].toString();
  QJsonObject result{{"format", "QSAR-1.0"},
                     {"productType", "ALOS1_" + kind},
                     {"softwareVersion", INSAR_VERSION},
                     {"source", j.a},
                     {"radar", j.task != 4},
                     {"coordinateDomain", j.task == 4 ? "map" : "radar"},
                     {"alos", m},
                     {"bands", bands},
                     {"report", "report.json"}};
  report["product"] = result;
  stage::save(dir.filePath("report.json"), report);
  if (j.task != 4)
    stage::save(path, result);
  tmp.setAutoRemove(false);
  return path;
}
} // namespace alosflow
