#pragma once
#include "services/Unified/Request.h"

namespace pipeline7 {
using Backend = compute::Backend<Request>;
const Backend &cpuBackend();

// A single call has the same validation, service parameters and returned
// product path as a resolved queue step. The backend must outlive the service.
class ProcessingService {
public:
  explicit ProcessingService(const Backend &backend = cpuBackend())
      : backend_(backend) {}
  ProcessingService(Backend &&) = delete;
  QString process(const Request &, Control &, Progress = {}) const;

private:
  const Backend &backend_;
};

// Legacy plan dispatch and single-operation callers share the default service.
QString execute(const Request &, Control &, Progress);
} // namespace pipeline7
