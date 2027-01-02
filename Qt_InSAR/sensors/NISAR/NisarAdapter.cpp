#include "sensors/NISAR/NisarAdapter.h"
#include "services/Unified/Radar.h"
#include "sensors/NISAR/NisarFiltered.h"
#include "sensors/NISAR/NisarRun.h"

namespace pipeline7 {
QString NisarAdapter::process(const Request &j, Control &ctl, Progress tick) {
  const auto &v = j.options;
  if (j.step() == "import" || j.step() == "los") {
    QString region;
    if (j.step() == "los") {
      nisar68::Reader input(j.input);
      check(input.kind == "RUNW" || input.kind == "GUNW", "LOS 需要 RUNW 或 GUNW");
      auto r = j.roi();
      region = QString("%1 %2 %3 %4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
    }
    auto param = v["frequency"].toString() + " " + j.pol + " " +
                 QString::number(v["threshold"].toDouble(.3), 'g', 16);
    return nisar68::execute(1, j.input, {}, j.output, param, v["sign"].toInt(),
                            region, {})
        .value("qsar")
        .toString();
  }
  auto product = platform7::readProduct(j.input);
  check(product.error.isEmpty(), product.error);
  check(product.sensor == sensor(), "产品所属卫星不匹配");
  if (j.step() == "filter") {
    check(product.type == "NISAR_RIFG", "需要 NISAR RIFG");
    auto p = radar::filterParams(j);
    p.rifgWindow = j.roi();
    p.rifgAmplitude = v["amplitude"].toBool();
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
  p.nisarWindow = QRect(QPoint(), size);
  p.filterHistory = "NISAR RIFG · 复用滤波相位";
  return radar::unwrap(p, ctl, tick);
}
} // namespace pipeline7
