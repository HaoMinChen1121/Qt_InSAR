#pragma once
#include <QString>
#include <atomic>
#include <functional>

namespace compute {
struct Control {
  std::atomic_bool stop{false}, paused{false};
};
using Progress = std::function<void(int, QString)>;

// A backend must implement the entire requested operation. A partially
// accelerated kernel alone does not establish support for a GPU operation.
// Callers can select a backend per service instance without global switches.
template <class Job> class Backend {
public:
  virtual ~Backend() = default;
  virtual QString name() const = 0;
  virtual bool supports(const Job &) const = 0;
  virtual QString run(const Job &, Control &, Progress) const = 0;
};
} // namespace compute
