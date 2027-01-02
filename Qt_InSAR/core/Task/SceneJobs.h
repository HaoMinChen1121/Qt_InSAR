#pragma once
#include "../../../InSAR_Unwrap/Experiment.h"
#include "core/Compute/Compute.h"
#include "products/Stage.h"
#include <QCryptographicHash>
#include <QLockFile>
#include <QRect>
#include <QSemaphore>
#include <QStorageInfo>
#include <QThread>
#include <algorithm>
#include <future>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif
namespace sceneJobs {
using stage::ensure;
inline QString cacheRoot() {
  QString root = compute::policy().path;
  ensure(QDir::isAbsolutePath(root), "缓存目录必须为绝对路径");
  ensure(QDir().mkpath(root), "无法创建缓存，请检查磁盘及写权限 " + root);
  return root;
}
struct Memory {
  qint64 total = 0, available = 0;
};
inline Memory memory() {
#ifdef Q_OS_WIN
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof(m);
  if (GlobalMemoryStatusEx(&m))
    return {qint64(m.ullTotalPhys), qint64(m.ullAvailPhys)};
#elif defined(Q_OS_LINUX)
  Memory m;
  QFile f("/proc/meminfo");
  if (f.open(QIODevice::ReadOnly))
    for (auto line : f.readAll().split('\n')) {
      auto a = line.simplified().split(' ');
      if (a.size() > 1 && a[0] == "MemTotal:")
        m.total = a[1].toLongLong() * 1024;
      if (a.size() > 1 && a[0] == "MemAvailable:")
        m.available = a[1].toLongLong() * 1024;
    }
  return m;
#endif
  return {};
}
inline int limit(Memory m, int active, int maximum, qint64 per, int goal = 80) {
  if (!m.total)
    return 1;
  auto spare = m.available - m.total * (100 - goal) / 100;
  if (spare < 0)
    return std::max(1, active - 1);
  return std::clamp(active + int(std::min<qint64>(maximum, spare / per)), 1,
                    maximum);
}
inline QString digest(QString path, const std::atomic_bool &stop) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!f.atEnd()) {
    ensure(!stop && (!compute::current || !compute::current->cancel), "已取消");
    auto chunk = f.read(1024 * 1024);
    if (chunk.isEmpty())
      return {};
    hash.addData(chunk);
  }
  return QString::fromLatin1(hash.result().toHex());
}
struct Cache {
  QDir root;
  QLockFile lock;
  static QString path(const experiment::Options &o, QString sensor, QRect roi,
                      int tile, int halo, bool map,
                      const std::atomic_bool &stop) {
    QJsonArray args{INSAR_VERSION,
                    sensor,
                    o.productPol,
                    o.threshold,
                    o.looks,
                    o.minimumPixels,
                    o.maxComponents,
                    o.componentCost,
                    o.diagnostics,
                    o.mcf,
                    map,
                    roi.x(),
                    roi.y(),
                    roi.width(),
                    roi.height(),
                    tile,
                    halo};
    for (int cut : o.rowCuts)
      args.append(cut);
    args.append("splitParents");
    args.append(o.refineDomain);
    for (int i : o.splitParents)
      args.append(i);
    args.append("nested20");
    for (int child : o.splitChildren)
      args.append(child);
    for (auto path : {o.phase, o.coherence, o.validity, o.water, o.exe}) {
      args.append(path);
      if (path.isEmpty())
        continue;
      auto sum = digest(path, stop);
      ensure(!sum.isEmpty(), "无法读取解缠输入 " + path);
      args.append(sum);
    }
    auto key = QCryptographicHash::hash(QJsonDocument(args).toJson(),
                                        QCryptographicHash::Sha256)
                   .toHex()
                   .left(32);
    return QDir(cacheRoot())
        .filePath(sensor + "_UNW_" + QString::fromLatin1(key));
  }
  Cache(const experiment::Options &o, QString sensor, QRect roi, int tile,
        int halo, bool map, const std::atomic_bool &stop)
      : root(path(o, sensor, roi, tile, halo, map, stop)),
        lock(root.path() + ".lock") {
    lock.setStaleLockTime(0);
    ensure(lock.tryLock(), "相同解缠任务正在运行或缓存不可写 " + root.path());
    ensure(!QFileInfo(root.path()).isSymLink() && root.mkpath("."),
           "无法创建解缠缓存 " + root.path());
  }
};
inline QJsonObject checks(const QDir &d, bool diagnostics,
                          const std::atomic_bool &stop) {
  QStringList files{"unw_phase", "conncomp", "mask", "reason", "reliability"};
  if (diagnostics)
    files << "residue" << "raw_unw_phase" << "rewrap_error";
  QJsonObject result;
  for (auto key : files) {
    auto sum = digest(d.filePath(key + ".tif"), stop);
    if (sum.isEmpty())
      return {};
    result[key] = sum;
  }
  return result;
}
constexpr qint64 MiB = 1024LL * 1024;
struct Ramp {
  int desired = 0, stable = 0;
  QString reason;
  int dispatch(const compute::Policy &p, int cap, int active, Memory m, int cpu,
               qint64 estimate, qint64 residentBytes, qint64 peak) {
    if (p.memoryGuard)
      return update(p, cap, active, m, cpu, estimate, residentBytes, peak);
    const bool first = desired == 0;
    if (first)
      desired = std::min(cap, p.initial);
    return scale(p, cap, cap, cpu, first, false);
  }

  // Memory-protected scheduling only.
  int update(const compute::Policy &p, int cap, int active, Memory m, int cpu,
             qint64 estimate, qint64 residentBytes, qint64 peak) {
    const bool first = desired == 0;
    if (first)
      desired = std::min(cap, p.initial);
    if (!m.total) {
      reason = "内存采样不可用，限制为单进程";
      return 1;
    }
    const auto floor = qint64(p.floorGB * 1024 * MiB);
    const auto spare =
        m.available - std::max(floor, p.automatic
                                          ? m.total * (100 - p.mem) / 100
                                          : qint64(0));
    // Reserve space for workers still reading input or growing their solver
    // heaps.
    const auto per =
        peak > 0 ? std::max(estimate / 3, peak * 5 / 4 + 192 * MiB) : estimate;
    const auto free = spare - std::max<qint64>(0, active * per - residentBytes);
    int room = std::min(cap, active + int(std::max<qint64>(0, free) / per));
    if (spare < 0 || room == 0) {
      stable = 0;
      desired = std::max(1, std::min(desired, active - 2));
      if (active == 0) {
        // The utilization target limits expansion. Allow one worker when
        // the system is below target and its estimate fits above the floor.
        const qint64 need = std::max(floor + per, m.available - spare);
        if (m.available >= need) {
          reason = "按最低预留启动单块，暂不扩容";
          return 1;
        }
        reason = QString("等待内存，单块预计需可用 %1 GiB，尚缺 %2 MiB")
                     .arg(need / (1024. * MiB), 0, 'f', 2)
                     .arg((need - m.available + MiB - 1) / MiB);
      } else {
        reason = "内存压力较高，等待运行中的分块完成";
      }
      return 0;
    }
    return scale(p, cap, room, cpu, first, peak == 0);
  }

private:
  int scale(const compute::Policy &p, int cap, int room, int cpu, bool first,
            bool awaitingPeak) {
    if (!p.automatic) {
      reason = room < cap ? "保留最低可用内存" : "手动并行上限";
      return room;
    }
    if (cpu >= p.cpu) {
      desired = std::max(1, desired - 2);
      stable = 0;
      reason = "CPU 达到目标，降低并行数";
    } else if (desired > room) {
      desired = room;
      stable = 0;
      reason = "按可用内存降低并行数";
    } else if (desired >= cap) {
      reason = "已达配置或处理器上限";
      stable = 0;
    } else if (cpu < 0 || first) {
      reason = "等待 CPU 负载采样";
      stable = 0;
    } else if (cpu > p.cpu - 5) {
      reason = "接近 CPU 目标，保持并行数";
      stable = 0;
    } else if (room < desired + 1) {
      reason = "预留内存后不足以继续扩容";
      stable = 0;
    } else if (++stable < (awaitingPeak ? 6 : 3)) {
      reason = awaitingPeak ? "等待子进程峰值采样" : "负载稳定性采样";
    } else {
      desired = std::min(room, desired + 2);
      stable = 0;
      reason = "资源充足，增加并行数";
    }
    return std::min(desired, room);
  }
};
struct Stats {
  QJsonArray decisions;
  QMutex mutex;
  qint64 rss = 0, peakBytes = 0;
  int allowed = 0;
  void observe(qint64 &last, qint64 now, qint64 high) {
    QMutexLocker lock(&mutex);
    rss += now - last;
    last = now;
    peakBytes = std::max(peakBytes, high);
  }

  int peak = 0, reused = 0, retries = 0;
};
inline QSemaphore &permits() {
  static QSemaphore gate(16);
  return gate;
}
template <class Work, class Tick>
void run(int n, int requested, int side, Stats &stats, Work work, Tick tick,
         const std::atomic_bool &stop, int rows = 0) {
  auto cfg = compute::policy();
  auto live = compute::current;
  const int cap = std::max(
      1, std::min({16, requested, cfg.budget(cfg.unwrap ? cfg.unwrap : 16),
                   cfg.maxJobs}));
  const qint64 per =
      256LL * 1024 * 1024 + qint64(side) * (rows > 0 ? rows : side) * 240;
  compute::Cpu cpu;
  QElapsedTimer sample;
  sample.start();
  cpu.sample();
  std::atomic_bool abort(false);
  std::vector<std::future<void>> active;
  active.reserve(cap);
  stats.allowed = cap;
  QElapsedTimer elapsed;
  elapsed.start();
  Ramp ramp;
  int desired = -1;
  int next = 0, done = 0;
  try {
    while (done < n) {
      ensure(!stop, "已取消分块解缠");
      int count = int(active.size());
      ensure(!live || !live->cancel, "已取消");
      qint64 rss, peak;
      {
        QMutexLocker lock(&stats.mutex);
        rss = stats.rss;
        peak = stats.peakBytes;
      }
      bool paused = live && live->paused;
      if (!paused && (desired < 0 || sample.elapsed() >= 1000)) {
        if (desired >= 0)
          cpu.sample();
        sample.restart();
        auto mem = memory();
        int old = desired;
        desired = ramp.dispatch(cfg, cap, count, mem, cpu.last, per, rss, peak);
        if (old != desired && stats.decisions.size() < 1024)
          stats.decisions.append(
              QJsonObject{{"ms", double(elapsed.elapsed())},
                          {"target", desired},
                          {"active", count},
                          {"cpuPct", cpu.last},
                          {"availableMiB", double(mem.available) / MiB},
                          {"reason", ramp.reason}});
      }
      if (paused) {
        desired = -1;
        ramp.stable = 0;
      }
      int target = paused ? 0 : desired;
      if (live) {
        QMutexLocker lock(&live->mutex);
        live->allowed = cap;
        live->rss = rss;
        live->peak = peak;
        live->target = target;
        live->reason = paused      ? "已暂停派发"
                       : next == n ? "所有分块已派发"
                       : count < target && !permits().available()
                           ? "等待全局空闲进程名额"
                           : ramp.reason;
      }
      while (next < n && int(active.size()) < target &&
             permits().tryAcquire()) {
        try {
          active.emplace_back(std::async(std::launch::async, [&, i = next] {
            struct Release {
              ~Release() { permits().release(); }
            } release;
            work(i, abort);
          }));
        } catch (...) {
          permits().release();
          throw;
        }
        ++next;
        stats.peak = std::max(stats.peak, int(active.size()));
      }
      bool ready = false;
      for (auto it = active.begin(); it != active.end();) {
        if (it->wait_for(std::chrono::milliseconds(0)) ==
            std::future_status::ready) {
          it->get();
          it = active.erase(it);
          tick(80 * (++done) / n);
          ready = true;
        } else
          ++it;
      }
      if (!ready)
        QThread::msleep(50);
    }
  } catch (...) {
    abort = true;
    for (auto &a : active)
      if (a.valid())
        a.wait();
    throw;
  }
}
} // namespace sceneJobs
