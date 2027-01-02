#pragma once
#include <QJsonObject>
#include <QJsonArray>
namespace platform7 {
struct SarBand {
  QString file, role, polarization, unit;
  int width = 0, height = 0;
  QJsonObject nativeFields;
};
} // namespace platform7
