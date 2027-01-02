#pragma once
#include "services/Unified/Request.h"
#include "products/ProductReader.h"
#include "domain/params/FilterParams.h"
#include "domain/params/UnwrappingParams.h"

namespace pipeline7 {
namespace radar {
FilterParams filterParams(const Request &);
UnwrappingParams unwrapParams(const Request &, const platform7::SarProduct &,
                               QSize &phaseSize);
QString filter(const FilterParams &, Control &, Progress);
QString unwrap(const UnwrappingParams &, Control &, Progress);
} // namespace radar
} // namespace pipeline7
