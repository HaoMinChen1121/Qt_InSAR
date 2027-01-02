#pragma once
#include <QJsonObject>
#include <QJsonArray>
namespace platform7 {
struct SarMetadata {
  QString version, source, frequency;
  double wavelengthM = 0; // 0 = not reported, not suitable for LOS conversion
  QJsonObject nativeFields;
  QJsonArray history;
};
} // namespace platform7
