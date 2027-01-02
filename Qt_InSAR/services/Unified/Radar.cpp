#include "services/Unified/Radar.h"
#include "services/Unified/ServiceCall.h"
#include "services/Filtering/FilterServiceImpl.h"
#include "services/Unwrapping/UnwrappingServiceImpl.h"

namespace pipeline7 {
namespace radar {
FilterParams filterParams(const Request &j) {
  const auto &v = j.options;
  FilterParams p;
  p.inputProductId = j.input;
  p.outputDir = j.output;
  p.polarization = j.pol;
  p.goldsteinAlpha = v["alpha"].toDouble(.6);
  p.goldsteinWindowSize = v["window"].toInt(32);
  p.coherenceThreshold = v["threshold"].toDouble(.30);
  return p;
}

UnwrappingParams unwrapParams(const Request &j,
                               const platform7::SarProduct &product,
                               QSize &phaseSize) {
  const auto &v = j.options;
  check(j.step() == "unwrap" && product.type == "FilteredPhase" &&
            product.nativeFields["radar"].toBool(),
        "需要已滤波的雷达坐标产品");
  UnwrappingParams p;
  p.mapGrid = false;
  p.mode = 1;
  p.polarization = j.pol;
  p.outputDir = j.output;
  p.source = j.input;
  p.looks = v["looks"].toDouble(23.8);
  p.coherenceThreshold = v["threshold"].toDouble(.30);
  p.minRegionSize = v["minArea"].toInt(100);
  p.filterHistory = "复用已有滤波相位";
  for (const auto &b : product.bands) {
    if (b.polarization != j.pol)
      continue;
    if (b.role == "wrapped") {
      check(p.phasePath.isEmpty(), "多个相位波段，请使用单次处理");
      p.phasePath = b.file;
      phaseSize = QSize(b.width, b.height);
    }
    if (b.role == "coherence") {
      check(p.coherencePath.isEmpty(), "多个相干波段");
      p.coherencePath = b.file;
    }
    if (b.role == "mask")
      p.validity = b.file;
  }
  check(QFileInfo(p.phasePath).isFile() && QFileInfo(p.coherencePath).isFile(),
        "缺少所选极化的相位或相干性");
  return p;
}

QString filter(const FilterParams &p, Control &ctl, Progress tick) {
  return callService<FilterServiceImpl>(p, ctl, tick);
}
QString unwrap(const UnwrappingParams &p, Control &ctl, Progress tick) {
  return callService<UnwrappingServiceImpl>(p, ctl, tick);
}
} // namespace radar
} // namespace pipeline7
