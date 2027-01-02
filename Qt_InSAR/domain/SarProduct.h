#pragma once
#include "domain/SarBand.h"
#include "domain/SarMetadata.h"
#include <QVector>

// Read-only projection. Keep sensor records for lossless access to e.g.
// NISAR percentiles, burst lists and ALOS orbit vectors. Never modify the
// manifest, infer science parameters from a filename or follow source links.
namespace platform7 {
struct SarProduct {
  QString sensor, type, domain, manifest, report, error, operation;
  QVector<SarBand> bands;
  SarMetadata metadata;
  QJsonObject nativeFields;
};

} // namespace platform7
