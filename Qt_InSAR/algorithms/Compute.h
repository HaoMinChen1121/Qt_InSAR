#pragma once
#include <QtCore>
#include <algorithm>
#include <atomic>
#include <future>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace compute {
inline QString defaultPath() {
#ifdef Q_OS_WIN
  return "E:/InSAR_Cache";
#else
  return QDir::temp().filePath("InSAR_Cache");
#endif
}
struct Policy {
  int cpu = 85, mem = 80, maxJobs = 4, reserve = 2, filter = 0, unwrap = 0,
      geo = 0;
  bool multi = true, automatic = true, clean = true, resume = true, gpu = false;
  QString path = defaultPath();
  int budget(int requested = 0) const {
    int n = qMax(1, QThread::idealThreadCount());
    return multi ? std::max(1, std::min({12, n - reserve, n * cpu / 100,
                                         requested ? requested : 12}))
                 : 1;
  }
  void sync(bool save = false) {
    QSettings s("QSAR", "Compute6912");
    auto field = [&](QString key, auto &v) {
      if (save)
        s.setValue(key, v);
      else
        v = s.value(key, v).template value<std::decay_t<decltype(v)>>();
    };
#define FIELD(x) field(#x, x)
    FIELD(cpu);
    FIELD(mem);
    FIELD(maxJobs);
    FIELD(reserve);
    FIELD(filter);
    FIELD(unwrap);
    FIELD(geo);
    FIELD(multi);
    FIELD(automatic);
    FIELD(clean);
    FIELD(resume);
    FIELD(path);
    FIELD(gpu);
#undef FIELD
  }
};
inline Policy policy() {
  Policy p;
  p.sync();
  return p;
}
struct Cpu {
  quint64 prev = 0, idle = 0;
  int last = -1;
  int sample() {
    quint64 total = 0, freeTicks = 0;
#ifdef Q_OS_WIN
    FILETIME i, k, u;
    auto val = [](FILETIME f) {
      return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime;
    };
    if (GetSystemTimes(&i, &k, &u)) {
      total = val(k) + val(u);
      freeTicks = val(i);
    }
#else
    QFile f("/proc/stat");
    if (f.open(QIODevice::ReadOnly)) {
      auto a = f.readLine().simplified().split(' ');
      for (int j = 1; j <= 8; j++)
        total += a.value(j).toULongLong();
      freeTicks = a.value(4).toULongLong() + a.value(5).toULongLong();
    }
#endif
    if (prev && total > prev)
      last = 100 - int(100 * (freeTicks - idle) / (total - prev));
    prev = total;
    idle = freeTicks;
    return last;
  }
};
enum State { Waiting, Running, Done, Failed, Retry, Empty, Reused };
struct Live {
  QMutex mutex;
  QString sensor, stage = "正在准备输入";
  int w = 0, h = 0, nx = 0, ny = 0;
  QVector<int> cells, steps;
  std::atomic_bool paused{false}, cancel{false}, finished{false};
  std::atomic_int target{0}, percent{0};
  QElapsedTimer clock;
  Live() { clock.start(); }
  void label(QString s) {
    QMutexLocker l(&mutex);
    stage = s;
  }
  void set(int i, int state, int step = 0) {
    QMutexLocker l(&mutex);
    cells[i] = state;
    steps[i] = step;
  }
};
inline thread_local Live *current = nullptr;
struct Bind {
  Live *old = current;
  explicit Bind(Live *p) { current = p; }
  ~Bind() { current = old; }
};
template <class F> void ranges(int n, int threads, F f) {
  if (threads <= 1 || n < 512) {
    f(0, n);
    return;
  }
  std::vector<std::future<void>> tasks;
  for (int k = 1; k < threads; k++)
    tasks.push_back(std::async(std::launch::async, f,
                               int(qint64(n) * k / threads),
                               int(qint64(n) * (k + 1) / threads)));
  f(0, n / threads);
  for (auto &t : tasks)
    t.get();
}
} // namespace compute
