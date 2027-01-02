#include "sensors/NISAR/NisarAdapter.h"
#include "services/Unified/Radar.h"
#include "sensors/NISAR/NisarFiltered.h"
#include "services/Unified/NisarService.h"

namespace pipeline7 {
QString NisarAdapter::process(const Request &j, Control &ctl, Progress tick) {
  const auto &v = j.options;
  if (j.step() == "import" || j.step() == "los") {
    QString region;
    if (j.step() == "los") {
      nisar68::Reader input(j.input);
      check(input.kind == "RUNW" || input.kind == "GUNW", "LOS 需要 RUNW 或 GUNW");
      region = parameters::referenceText(v);
      check(!v.contains("dem") || input.kind == "GUNW", "诊断 DEM 仅适用于 GUNW");
    }
    const NisarJob job{1, j.input, {}, j.output, v["frequency"].toString(), j.pol,
                       v["threshold"].toDouble(.3), v["sign"].toInt(), region, {}, v["dem"].toString()};
    return runNisar(job).value("qsar").toString();
  }
  auto product = platform7::readProduct(j.input);
  check(product.error.isEmpty(), product.error);
  check(product.sensor == sensor(), "产品所属卫星不匹配");
  if (j.step() == "filter") {
    check(product.type == "NISAR_RIFG", "需要 NISAR RIFG");
    auto p = radar::filterParams(j);
    check(p.rifgWindow.width() >= p.goldsteinWindowSize &&
              p.rifgWindow.height() >= p.goldsteinWindowSize &&
              qint64(p.rifgWindow.width()) * p.rifgWindow.height() <= 100000000,
          "RIFG 选区尺寸无效");
    return radar::filter(p, ctl, tick);
  }
  QSize size;
  auto p = radar::unwrapParams(j, product, size);
  check(!nisar14::info(j.input).isEmpty() && !size.isEmpty(),
        "缺少 NISAR 网格");
  p.nisarWindow = v.contains("roi") ? j.roi() : QRect(QPoint(), size);
  p.filterHistory = "NISAR RIFG · 复用滤波相位";
  return radar::unwrap(p, ctl, tick);
}
} // namespace pipeline7
