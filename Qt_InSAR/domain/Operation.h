#pragma once
#include "core/Compute/Backend.h"
#include <QMap>
#include <QStringList>

namespace pipeline7 {
inline QStringList mapLosFields() {
  return {"referenceMode", "roi", "areas", "grade", "limit", "coherenceFile",
          "dem", "delayFile", "asfPhase", "asfLos"};
}
struct Request;
using compute::Control;
using compute::Progress;
struct Spec {
  QString title;
  QStringList options;
  bool pair = false;
  // Only applies to $prev links. Standalone files still use the native readers.
  QStringList upstream;
  bool singleChannel = true;
  QString requiredPriorFlag;
};
using Operations = QMap<QString, Spec>;
} // namespace pipeline7
