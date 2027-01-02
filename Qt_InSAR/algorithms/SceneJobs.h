#pragma once
#include "../../InSAR_Unwrap/Experiment.h"
#include "Compute.h"
#include "domain/Stage.h"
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
    QJsonArray args{
        INSAR_VERSION,   sensor,        o.productPol, o.threshold, o.looks,
        o.minimumPixels, o.diagnostics, o.mcf,        map,         roi.x(),
        roi.y(),         roi.width(),   roi.height(), tile,        halo};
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
struct Stats {
  int peak = 0, reused = 0, retries = 0;
};
inline QSemaphore &permits() {
  static QSemaphore gate(4);
  return gate;
}
template <class Work, class Tick>
void run(int n, int requested, int side, Stats &stats, Work work, Tick tick,
         const std::atomic_bool &stop) {
  auto cfg = compute::policy();
  auto live = compute::current;
  const int cap = std::max(
      1, std::min({4, requested, cfg.budget(cfg.unwrap), cfg.maxJobs}));
  const qint64 per = 256LL * 1024 * 1024 + qint64(side) * side * 240;
  compute::Cpu cpu;
  QElapsedTimer sample;
  sample.start();
  cpu.sample();
  std::atomic_bool abort(false);
  std::vector<std::future<void>> active;
  active.reserve(cap);
  int next = 0, done = 0;
  try {
    while (done < n) {
      ensure(!stop, "已取消分块解缠");
      int count = int(active.size());
      if (sample.elapsed() >= 1000) {
        cpu.sample();
        sample.restart();
      }
      ensure(!live || !live->cancel, "已取消");
      int target = cfg.automatic
                       ? std::min((done || cpu.last >= 0) ? cap : 2,
                                  limit(memory(), count, cap, per, cfg.mem))
                       : cap;
      if (cfg.automatic && cpu.last >= cfg.cpu)
        target = std::min(target, std::max(1, count - 1));
      if (live) {
        if (live->paused)
          target = 0;
        live->target = target;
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
