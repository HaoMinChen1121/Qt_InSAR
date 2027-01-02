#pragma once
#include "services/Unified/Request.h"
#include "services/Unified/PreparedCall.h"

namespace pipeline7 {
// These services execute synchronously in the caller's worker thread.
// Do not queue captures of stack variables to the UI thread.
template <class Service, class Params>
QString callService(const Params &params, Control &ctl, Progress tick) {
  Service service;
  QString error, path;
  bool success = false;
  QObject::connect(
      &service, &IProcessingService::progressChanged, &service,
      [&](int pct, QString msg) {
        if (ctl.stop)
          service.cancel();
        tick(pct, msg);
      },
      Qt::DirectConnection);
  QObject::connect(
      &service, &IProcessingService::errorOccurred, &service,
      [&](QString msg) { error = msg; }, Qt::DirectConnection);
  QObject::connect(
      &service, &IProcessingService::finished, &service,
      [&](bool ok, QString result) {
        success = ok;
        path = result;
      },
      Qt::DirectConnection);
  auto invoke = prepareService(service, params);
  check(!ctl.stop, "操作已取消");
  invoke();
  check(success && !path.isEmpty(),
        error.isEmpty() ? QString("服务未生成成果") : error);
  return path;
}
} // namespace pipeline7
