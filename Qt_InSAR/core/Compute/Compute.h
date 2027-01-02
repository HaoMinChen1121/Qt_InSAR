#pragma once
#include <QtCore>
#include <algorithm>
#include <atomic>
#include <memory>
#include <future>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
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
  int cpu = 85, mem = 80, maxJobs = 16, initial = 4, threads = 18, reserve = 2,
      filter = 0, unwrap = 0, geo = 0;
  double floorGB = 2.5;
  bool memoryGuard = false;
  bool multi = true, automatic = true, clean = true, resume = true, gpu = false, verifyAllAngles = false;
  QString path = defaultPath();
  int budget(int requested = 0) const {
    int n = qMax(1, QThread::idealThreadCount());
    return multi ? std::max(1, std::min({threads, n - reserve,
                                         requested ? requested : 18}))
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
    FIELD(threads);
    FIELD(initial);
    FIELD(floorGB);
    FIELD(cpu);
    FIELD(mem);
    FIELD(maxJobs);
    FIELD(reserve);
    FIELD(filter);
    FIELD(unwrap);
    FIELD(geo);
    FIELD(multi);
    FIELD(automatic);
    FIELD(memoryGuard);
    FIELD(clean);
    FIELD(resume);
    FIELD(path);
    FIELD(gpu);
    FIELD(verifyAllAngles);
    threads = std::clamp(threads, 1, 18);
    initial = std::clamp(initial, 1, 16);
    maxJobs = std::clamp(maxJobs, 1, 16);
    floorGB = std::clamp(floorGB, .5, 128.);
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
enum State { Waiting, Running, Done, Failed, Retry, Empty, Reused, NoComponent };
struct CoreLoad {
  QVector<QPair<quint64, quint64>> previous;
  QString sample() {
    QVector<QPair<quint64, quint64>> now;
#ifdef Q_OS_WIN
    struct Times {
      LARGE_INTEGER idle, kernel, user, dpc, interrupt;
      ULONG count;
    };
    using Query = LONG(WINAPI *)(ULONG, PVOID, ULONG, PULONG);
    static auto query = reinterpret_cast<Query>(GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    std::vector<Times> times(256);
    ULONG bytes = 0;
    if (query && query(8, times.data(), ULONG(times.size() * sizeof(Times)),
                       &bytes) >= 0) {
      for (size_t i = 0; i < bytes / sizeof(Times) && i < times.size(); i++) {
        auto &v = times[i];
        now.append(qMakePair(quint64(v.kernel.QuadPart + v.user.QuadPart),
                             quint64(v.idle.QuadPart)));
      }
    }
#elif defined(Q_OS_LINUX)
    QFile f("/proc/stat");
    if (f.open(QIODevice::ReadOnly))
      for (auto line : f.readAll().split('\n')) {
        auto a = line.simplified().split(' ');
        if (!a[0].startsWith("cpu") || a[0].size() == 3)
          continue;
        quint64 total = 0;
        for (int j = 1; j <= 8; j++)
          total += a.value(j).toULongLong();
        now.append(qMakePair(total, a.value(4).toULongLong() +
                                        a.value(5).toULongLong()));
      }
#endif
    QStringList loads;
    for (int i = 0; i < now.size(); i++) {
      auto old = previous.value(i);
      auto dt = now[i].first - old.first, di = now[i].second - old.second;
      loads << QString("%1·%2").arg(i).arg(
          old.first && dt && di <= dt
              ? QString::number(100 - 100 * di / dt) + "%"
              : "—");
    }
    previous = now;
    return loads.isEmpty() ? QString("不可用") : loads.join("   ");
  }
};
inline QPair<qint64, qint64> resident(qint64 pid) {
  qint64 currentBytes = 0, peak = 0;
#ifdef Q_OS_WIN
  using Counters = PROCESS_MEMORY_COUNTERS;
  using Read = BOOL(WINAPI *)(HANDLE, Counters *, DWORD);
  static auto read = reinterpret_cast<Read>(GetProcAddress(
      GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo"));
  if (read && pid > 0) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ,
                           FALSE, DWORD(pid));
    if (h) {
      Counters c{};
      c.cb = sizeof(c);
      if (read(h, &c, sizeof(c))) {
        currentBytes = c.WorkingSetSize;
        peak = c.PeakWorkingSetSize;
      }
      CloseHandle(h);
    }
  }
#elif defined(Q_OS_LINUX)
  QFile f(QString("/proc/%1/status").arg(pid));
  if (f.open(QIODevice::ReadOnly))
    for (auto l : f.readAll().split('\n')) {
      auto a = l.simplified().split(' ');
      if (a[0] == "VmRSS:")
        currentBytes = a.value(1).toLongLong() * 1024;
      if (a[0] == "VmHWM:")
        peak = a.value(1).toLongLong() * 1024;
    }
#endif
  return {currentBytes, std::max(peak, currentBytes)};
}
struct Live {
  QString reason = "正在准备";
  int allowed = 0;
  qint64 rss = 0, peak = 0;
  QVector<qint64> startMs, elapsedMs;

  QMutex mutex;
  QString sensor, stage = "正在准备输入";
  bool taskGrid=false;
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
    if (startMs.size() != cells.size()) {
      startMs.fill(-1, cells.size());
      elapsedMs.fill(-1, cells.size());
    }
    if (startMs[i] < 0)
      startMs[i] = clock.elapsed();
    if (state != Running && state != Retry)
      elapsedMs[i] = clock.elapsed() - startMs[i];
    cells[i] = state;
    steps[i] = step;
  }
};
// The desktop installs a presenter before starting worker threads.
// No presenter is needed by headless clients.
using MonitorPresenter = void (*)(std::shared_ptr<Live>);
inline std::atomic<MonitorPresenter> monitorPresenter{nullptr};
inline void requestMonitor(const std::shared_ptr<Live> &job) {
  if (auto present = monitorPresenter.load())
    present(job);
}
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
