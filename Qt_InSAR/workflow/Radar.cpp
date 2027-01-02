#include "ServiceCall.h"
#include "algorithms/NisarFiltered.h"
#include "domain/SarProduct.h"
#include "domain/product/InterferogramProduct.h"
#include "services/impl/FilterServiceImpl.h"
#include "services/impl/UnwrappingServiceImpl.h"
namespace pipeline7 {
QString radar(const Request &j, Control &ctl, Progress tick) {
  auto product = platform7::readProduct(j.input);
  check(product.error.isEmpty(), product.error);
  bool nisar = j.sensor() == "NISAR";
  check(product.sensor == j.sensor() || (!nisar && product.sensor.isEmpty() &&
                                         product.type == "Interferogram"),
        "产品所属卫星不匹配");
  auto v = j.options;
  if (j.step() == "filter") {
    FilterParams p;
    p.inputProductId = j.input;
    p.outputDir = j.output;
    p.polarization = j.pol;
    p.goldsteinAlpha = v["alpha"].toDouble(.6);
    p.goldsteinWindowSize = v["window"].toInt(32);
    p.coherenceThreshold = v["threshold"].toDouble(.30);
    if (nisar) {
      check(product.type == "NISAR_RIFG", "需要 NISAR RIFG");
      p.rifgWindow = j.roi();
      p.rifgAmplitude = v["amplitude"].toBool();
      check(p.rifgWindow.width() >= p.goldsteinWindowSize &&
                p.rifgWindow.height() >= p.goldsteinWindowSize &&
                qint64(p.rifgWindow.width()) * p.rifgWindow.height() <=
                    100000000,
            "RIFG 选区尺寸无效");
    } else {
      check(product.type == "Interferogram", "需要 Sentinel-1 干涉图");
      p.complexPath = InterferogramProduct::load(j.input).complexIfg(j.pol);
      check(!p.complexPath.isEmpty() && QFileInfo(p.complexPath).isFile(),
            "缺少雷达复数干涉图");
    }
    return callService<FilterServiceImpl>(p, ctl, tick);
  }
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
  int w = 0, h = 0;
  for (const auto &b : product.bands) {
    if (b.polarization != j.pol)
      continue;
    if (b.role == "wrapped") {
      check(p.phasePath.isEmpty(), "多个相位波段，请使用单次处理");
      p.phasePath = b.file;
      w = b.width;
      h = b.height;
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
  if (nisar) {
    check(!nisar14::info(j.input).isEmpty() && w > 0 && h > 0,
          "缺少 NISAR 网格");
    p.nisarWindow = QRect(0, 0, w, h);
    p.filterHistory = "NISAR RIFG · 复用滤波相位";
  } else {
    auto d = QFileInfo(j.input).dir();
    p.radarLookup = provenance::resolve(
        d, stage::read(d.filePath("filtered_quality.json")), "radarLookup");
  }
  return callService<UnwrappingServiceImpl>(p, ctl, tick);
}
} // namespace pipeline7
