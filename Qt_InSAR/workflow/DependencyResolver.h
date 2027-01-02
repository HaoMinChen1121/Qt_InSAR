#pragma once
#include "services/Unified/Request.h"
namespace pipeline7 {
inline bool dependsOnPrevious(const Request &r) {
  return r.input == "$prev" || r.secondary == "$prev";
}
inline bool resolvePrevious(Request &r, const QString &path) {
  if (!dependsOnPrevious(r))
    return true;
  if (path.isEmpty())
    return false;
  if (r.input == "$prev")
    r.input = path;
  if (r.secondary == "$prev")
    r.secondary = path;
  return true;
}
} // namespace pipeline7
