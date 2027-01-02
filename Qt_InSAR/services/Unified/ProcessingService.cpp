#include "services/Unified/ProcessingService.h"

namespace pipeline7 {
namespace {
// The CPU implementation retains native resource policies, including the
// optional qsarAngles helper. It does not advertise a full CUDA backend.
class CpuBackend final : public Backend {
  using Handler = QString (*)(const Request &, Control &, Progress);
  QMap<QString, Handler> routes;

public:
  CpuBackend() {
    visitAdapters([&](auto adapter) {
      const auto steps = adapter.operations();
      for (const auto &step : steps.keys())
        routes.insert(adapter.sensor() + "/" + step, &decltype(adapter)::process);
    });
  }
  QString name() const override { return "CPU"; }
  bool supports(const Request &j) const override { return routes.contains(j.key); }
  QString run(const Request &j, Control &ctl, Progress tick) const override {
    auto handler = routes.value(j.key);
    check(handler != nullptr, "没有匹配的处理服务 " + j.key);
    return handler(j, ctl, tick);
  }
};
} // namespace

const Backend &cpuBackend() {
  static const CpuBackend cpu;
  return cpu;
}

QString ProcessingService::process(const Request &j, Control &ctl,
                                   Progress tick) const {
  j.validate(false);
  check(!ctl.stop, "操作已取消");
  check(backend_.supports(j), backend_.name() + " 不支持 " + j.key);
  check(QFileInfo(j.input).exists() &&
            (j.secondary.isEmpty() || QFileInfo(j.secondary).exists()),
        "输入不存在");
  if (!j.output.isEmpty())
    check(QDir().mkpath(j.output), "输出目录不可用");
  if (!tick)
    tick = [](int, QString) {};
  auto path = backend_.run(j, ctl, tick);
  check(!path.isEmpty() && QFileInfo(path).isFile(), "未返回成果文件");
  return path;
}

QString execute(const Request &j, Control &ctl, Progress tick) {
  return ProcessingService().process(j, ctl, tick);
}
} // namespace pipeline7
