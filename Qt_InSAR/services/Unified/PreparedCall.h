#pragma once
#include "services/IProcessingService.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFuture>

namespace pipeline7 {
// Configure on the owning thread before dispatch. The application retains the
// service (including its GUI signal connections) until its future finishes.
// A workflow instead owns a fresh service in the executing worker.
template<class Service, class Params>
auto prepareService(Service &service, const Params &params) {
    service.setParams(params);
    return [target = static_cast<IProcessingService *>(&service)] {
        target->execute();
    };
}
template<class Service, class Params>
QFuture<void> launchService(Service &service, const Params &params) {
    return QtConcurrent::run(prepareService(service, params));
}
} // namespace pipeline7
