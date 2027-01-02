#pragma once
#include "products/Stage.h"
#include "domain/params/UnwrappingParams.h"
namespace nisar14 {
inline QJsonObject info(QString path) {
  auto manifest = stage::read(path);
  if (manifest["productType"] != "FilteredPhase" || !manifest["radar"].toBool())
    return {};
  auto meta = manifest["nisar"].toObject();
  if (meta.isEmpty())
    meta = stage::read(QFileInfo(path).dir().filePath(
        "filtered_quality.json"))["filterQuality"]
               .toObject()["rifg"]
               .toObject();
  return meta;
}
inline QString layer(QString path, QString type) {
  auto manifest = stage::read(path);
  for (auto b : manifest["bands"].toArray()) {
    auto obj = b.toObject();
    if (obj["layerType"] != type)
      continue;
    auto name = obj["file"].toString();
    if (name != QFileInfo(name).fileName() || name.isEmpty())
      return {};
    return QFileInfo(path).dir().filePath(name);
  }
  return {};
}
inline void bindFiltered(UnwrappingParams &p, QString path) {
  p.source = path;
  p.phasePath = layer(path, "phase");
  p.coherencePath = layer(path, "coherence");
  p.validity = layer(path, "validity");
  p.radarLookup.clear();
  p.concentrationPath.clear();
  p.mapGrid = false;
}
} // namespace nisar14
