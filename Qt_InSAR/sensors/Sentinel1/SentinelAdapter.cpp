#include "sensors/Sentinel1/SentinelAdapter.h"
#include "services/Unified/Radar.h"
#include "products/Provenance.h"
#include "products/Stage.h"
#include "domain/product/InterferogramProduct.h"

namespace pipeline7 {
QString sentinel(const Request &, Control &, Progress);

QString SentinelAdapter::process(const Request &j, Control &ctl, Progress tick) {
  if (j.step() != "filter" && j.step() != "unwrap")
    return sentinel(j, ctl, tick);
  auto product = platform7::readProduct(j.input);
  check(product.error.isEmpty(), product.error);
  check(product.sensor == sensor() ||
            (product.sensor.isEmpty() && product.type == "Interferogram"),
        "产品所属卫星不匹配");
  if (j.step() == "filter") {
    check(product.type == "Interferogram", "需要 Sentinel-1 干涉图");
    auto p = radar::filterParams(j);
    p.complexPath = InterferogramProduct::load(j.input).complexIfg(j.pol);
    check(!p.complexPath.isEmpty() && QFileInfo(p.complexPath).isFile(),
          "缺少雷达复数干涉图");
    return radar::filter(p, ctl, tick);
  }
  QSize size;
  auto p = radar::unwrapParams(j, product, size);
  check(p.snaphu || QFileInfo(p.concentrationPath).isFile(),
        "质量引导解缠需要相位集中度波段");
  auto d = QFileInfo(j.input).dir();
  p.radarLookup = provenance::resolve(
      d, stage::read(d.filePath("filtered_quality.json")), "radarLookup");
  return radar::unwrap(p, ctl, tick);
}
} // namespace pipeline7
