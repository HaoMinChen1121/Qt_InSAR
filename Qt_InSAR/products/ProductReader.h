#pragma once
#include "domain/SarProduct.h"
#include "products/ProductDirectory.h"
namespace platform7 {
// Shared by the reader, catalog and existing maintenance checks.
inline const QMap<QString, QString> &auxiliaryRoles() {
    static const QMap<QString, QString> references{{"phase", "wrapped"},
                                                   {"coh", "coherence"},
                                                   {"mask", "mask"},
                                                   {"ifg", "complex"},
                                                   {"flat", "flat_complex"},
                                                   {"flat_phase", "flat_phase"},
                                                   {"diff", "diff_complex"},
                                                   {"diff_phase", "wrapped"},
                                                   {"iq", "iq"}};
    return references;
}
inline workflow::Step productStep(const QJsonObject &root, const QJsonObject &record) {
  const auto type = root.value("productType").toString();
  if ((type == "NISAR_RUNW" || type == "NISAR_GUNW") &&
      root.value("operation") == "los")
    return workflow::describe("07_LOS");
  const auto step = workflow::describe(record.value("stage").toString(), type);
  return step.code.isEmpty() ? workflow::describe({}, type) : step;
}
namespace productDetail {
inline QString resolve(const QDir &dir, QString path) {
  if (path.trimmed().isEmpty())
    return {};
  return QDir::cleanPath(dir.absoluteFilePath(path.replace('\\', '/')));
}
inline QString roleFor(QString name, QString type, QString file) {
  name = name.trimmed().toLower();
  if (type.startsWith("ALOS1_") &&
      QStringList{"raw", "flat", "terrain", "multilook"}.contains(name))
    return "wrapped";
  if (name == "phase") {
    if (file.endsWith("_interp_delta_geo.tif", Qt::CaseInsensitive))
      return "interpolation_delta";
    if (QStringList{"UnwrappedPhase", "GeocodedPhase", "ALOS1_UNW", "ALOS1_GEO",
                    "NISAR_RUNW", "NISAR_GUNW"}
            .contains(type))
      return "unwrapped";
    if (QStringList{"FilteredPhase", "Interferogram", "ALOS1_IFG",
                    "ALOS1_FILTERED", "NISAR_RIFG"}
            .contains(type))
      return "wrapped";
  }
  static const QMap<QString, QString> aliases{
      {"wrappedphase", "wrapped"},
      {"wrapped_phase_rad", "wrapped"},
      {"unwrapped_phase_rad", "unwrapped"},
      {"displacement", "los"},
      {"los_mm", "los"},
      {"grade", "reliability"},
      {"conncomp", "components"},
      {"connected_components", "components"},
      {"rawcoherence", "coherence"},
      {"coh", "coherence"},
      {"validity", "mask"}};
  return aliases.value(name, name);
}
inline void metadataFor(SarProduct &out, const QJsonObject &root,
                        const QJsonObject &record) {
  auto meta = root["metadata"].toObject();
  auto nisar = root["nisar"].toObject();
  if (nisar.isEmpty())
    nisar = meta["nisar"].toObject();
  auto &m = out.metadata;
  m.version =
      root["softwareVersion"].toString(root["version"].toVariant().toString());
  m.source = root["sourceProductRelative"].toString(
      root["sourceProduct"].toString(root["source"].toString(
          root["sourcePath"].toString(root["sourceMaster"].toString()))));
  for (QString key : {"processingHistory", "history"})
    for (auto event : root[key].toArray())
      m.history.append(event);
  if (m.history.isEmpty()) {
    for (auto stage : root["stages"].toArray())
      if (!stage.toString().trimmed().isEmpty())
        m.history.append(QJsonObject{{"name", stage}});
  }
  out.sensor = root["sensor"].toString(record["sensor"].toString());
  // A portable copy's directory can be marked QSAR regardless of the source.
  if (out.sensor == "QSAR") out.sensor.clear();
  if (out.type.startsWith("ALOS1_") || root["alos"].isObject()) {
    out.sensor = "ALOS1";
    m.nativeFields = root["alos"].toObject();
    m.wavelengthM =
        m.nativeFields["geometry"].toObject()["wavelength"].toDouble();
  } else if (out.type.startsWith("NISAR_") || !nisar.isEmpty()) {
    out.sensor = "NISAR";
    m.nativeFields = nisar;
    m.wavelengthM = nisar["wavelength_m"].toDouble();
    m.frequency = nisar["frequency"].toString();
  } else {
    m.nativeFields = meta;
    m.wavelengthM = meta["processing"]
                        .toObject()["interferogram"]
                        .toObject()["wavelength"]
                        .toDouble();
    if (out.sensor.isEmpty() &&
        (meta.contains("tops") || m.source.startsWith("S1A_") ||
         m.source.startsWith("S1B_")))
      out.sensor = "S1";
  }
  if (!(m.wavelengthM > 0))
    m.wavelengthM = root["observation"].toObject()["wavelengthM"].toDouble();
  if (!(m.wavelengthM > 0)) m.wavelengthM = 0;
  out.domain = root["coordinateDomain"].toString();
  if (out.domain.isEmpty() && root["radar"].isBool())
    out.domain = root["radar"].toBool() ? "radar" : "map";
  if (out.domain.isEmpty()) {
    if (QStringList{"GeocodedPhase", "LOSDisplacement", "ALOS1_GEO",
                    "NISAR_GUNW"}
            .contains(out.type))
      out.domain = "map";
    else if (out.type.startsWith("ALOS1_") || out.type == "NISAR_RUNW" ||
             out.type == "NISAR_RIFG")
      out.domain = "radar";
  }
  out.operation = productStep(root, record).code;
}
} // namespace productDetail

inline SarProduct describeProduct(QString path, const QJsonObject &root,
                                  const QJsonObject &record) {
  SarProduct out;
  out.manifest = QFileInfo(path).absoluteFilePath();
  auto dir = QFileInfo(out.manifest).absoluteDir();
  out.nativeFields = root;
  out.type = root["productType"].toString();
  if (out.type.isEmpty()) {
    out.error = "清单缺少产品类型";
    return out;
  }
  productDetail::metadataFor(out, root, record);
  out.report = productDetail::resolve(
      dir, root["report"].toString(root["metadata"]
                                       .toObject()["quality"]
                                       .toObject()["detailFile"]
                                       .toString()));
  for (auto item : root["bands"].toArray()) {
    const auto b = item.toObject();
    const auto file = productDetail::resolve(dir, b["file"].toString());
    if (file.isEmpty()) {
      out.error = "波段路径为空";
      continue;
    }
    if (out.sensor.isEmpty() && QFileInfo(file).fileName().startsWith("S1_"))
      out.sensor = "S1";
    SarBand band;
    band.file = file;
    band.nativeFields = b;
    band.polarization = b["polarization"].toString(
        out.metadata.nativeFields["polarization"].toString());
    band.unit = b["unit"].toString();
    band.width = b["width"].toInt();
    band.height = b["height"].toInt();
    QString role;
    for (auto key : {"role", "layerType", "name"}) {
      role = b[key].toString().trimmed();
      if (!role.isEmpty())
        break;
    }
    // Older single-band phase manifests predate layerType.
    if (role.isEmpty() && (out.type == "UnwrappedPhase" ||
        out.type == "FilteredPhase" || out.type == "GeocodedPhase") &&
        root["bands"].toArray().size() == 1)
      role = "phase";
    band.role = productDetail::roleFor(role, out.type, file);
    if (band.unit.isEmpty() && band.role == "los" &&
        (b["name"] == "los_mm" || out.type == "LOSDisplacement"))
      band.unit = "mm";
    out.bands.append(band);
    // Legacy S1 bundles have additional files on a single band entry.
    const auto &references = auxiliaryRoles();
    for (auto it = references.cbegin(); it != references.cend(); ++it) {
      QString extra = productDetail::resolve(dir, b[it.key()].toString());
      if (extra.isEmpty() || extra == file)
        continue;
      auto aux = band;
      aux.file = extra;
      aux.role = it.value();
      aux.unit.clear();
      aux.nativeFields =
          QJsonObject{{"file", b[it.key()]}, {"layerType", aux.role}};
      out.bands.append(aux);
    }
  }
  if (out.bands.isEmpty())
    out.error = "无波段记录";
  return out;
}
inline SarProduct readProduct(QString path) {
  SarProduct failure;
  failure.manifest = QFileInfo(path).absoluteFilePath();
  QFile file(path);
  if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
    failure.error = "清单不可读";
    return failure;
  }
  constexpr int limit = 32 * 1024 * 1024;
  const auto data = file.read(limit + 1);
  if (data.size() > limit) {
    failure.error = "清单超过 32 MiB";
    return failure;
  }
  auto doc = QJsonDocument::fromJson(data);
  if (!doc.isObject()) {
    failure.error = "清单格式错误";
    return failure;
  }
  return describeProduct(path, doc.object(), productdir::origin(path));
}
inline SarBand bandForFile(const SarProduct &p, QString path) {
  auto file = QFileInfo(path).absoluteFilePath();
  for (const auto &b : p.bands)
    if (b.file == file)
      return b;
  return {};
}
inline SarProduct productForBand(QString path) {
  auto dir = QFileInfo(path).absoluteDir();
  for (int level = 0; level < 2; ++level) {
    auto files = dir.entryList(QStringList{"*.qsar"}, QDir::Files, QDir::Name);
    for (auto name : files) {
      auto p = readProduct(dir.filePath(name));
      if (p.error.isEmpty() && !bandForFile(p, path).file.isEmpty())
        return p;
    }
    if (!QStringList{"data", "radar", "geocoded", "quality"}.contains(
            dir.dirName().toLower()) ||
        !dir.cdUp())
      break;
  }
  SarProduct failure;
  failure.error = "未找到引用该波段的清单";
  return failure;
}
} // namespace platform7
