#pragma once
#include <QStringList>

namespace platform7 {
// Preserve the order and defaults used by the two existing dialogs.
inline const QStringList &linearChannels() {
  static const QStringList channels{"VV", "VH", "HH", "HV"};
  return channels;
}
inline const QStringList &nisarProductChannels() {
  static const QStringList channels{"HH", "VV", "HV", "VH", "RH", "RV", "LH", "LV"};
  return channels;
}
} // namespace platform7
