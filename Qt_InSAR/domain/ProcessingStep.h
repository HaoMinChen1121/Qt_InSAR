#pragma once
#include <QMap>
#include <QString>
namespace workflow {
struct Step {
  QString code, title;
};
// Directory records describe operations. Imported products describe the data
// available after import, not a claim that we ran earlier processing steps.
inline Step describe(QString stage, QString product = {}) {
  static const QMap<QString, Step> stages{
      {"01_COREG", {"register", "配准"}},
      {"01_COREG_IFG", {"register_ifg", "配准与干涉"}},
      {"01_RSLC_IFG", {"rslc_ifg", "RSLC 干涉"}},
      {"02_IFG", {"ifg", "干涉"}},
      {"02_DIFF_IFG", {"diff_ifg", "差分干涉"}},
      {"04_FILTER", {"filter", "滤波"}},
      {"05_UNWRAP", {"unwrap", "解缠"}},
      {"06_GEOCODE", {"geocode", "地理编码"}},
      {"07_LOS", {"los", "LOS 位移"}}};
  if (stage.startsWith("00_"))
    return {"import", "导入"};
  if (stages.contains(stage))
    return stages.value(stage);
  if (!stage.isEmpty())
    return {};
  static const QMap<QString, QString> types{
      {"ALOS1_SLC", "00_SLC"},         {"RegisteredSLC", "01_COREG"},
      {"Interferogram", "02_IFG"},     {"ALOS1_IFG", "02_IFG"},
      {"FilteredPhase", "04_FILTER"},  {"ALOS1_FILTERED", "04_FILTER"},
      {"UnwrappedPhase", "05_UNWRAP"}, {"ALOS1_UNW", "05_UNWRAP"},
      {"GeocodedPhase", "06_GEOCODE"}, {"ALOS1_GEO", "06_GEOCODE"},
      {"LOSDisplacement", "07_LOS"},   {"NISAR_RIFG", "00_RIFG"},
      {"NISAR_RUNW", "00_RUNW"},       {"NISAR_GUNW", "00_GUNW"}};
  return types.contains(product) ? describe(types.value(product)) : Step{};
}
} // namespace workflow
