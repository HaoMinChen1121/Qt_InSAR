#pragma once
#include "services/Unified/ProcessingService.h"
#include "workflow/DependencyResolver.h"
#include <QElapsedTimer>
#include <QThread>
#include <QVector>

namespace pipeline7 {
using Dispatch = std::function<QString(const Request &, Control &, Progress)>;
using Notify = std::function<void(int, QJsonObject)>;
// A concrete input starts a new chain. Dependencies never cross a failed step.
inline QJsonArray run(QVector<Request> jobs, Control &ctl, Dispatch dispatch,
                      Notify notify) {
  check(!jobs.isEmpty(), "任务为空");
  for (int i = 0; i < jobs.size(); i++)
    jobs[i].validate(i > 0);
  QString last;
  QJsonArray results;
  for (int i = 0; i < jobs.size(); i++) {
    while (ctl.paused && !ctl.stop)
      QThread::msleep(80);
    auto j = jobs[i];
    auto event = j.json();
    QElapsedTimer elapsed;
    elapsed.start();
    if (ctl.stop)
      event["state"] = "已取消";
    else if (!resolvePrevious(j, last))
      event["state"] = "依赖失败";
    else {
      event = j.json();
      try {
        auto tick = [&](int pct, QString msg) {
          notify(i, {{"state", "运行中"}, {"percent", pct}, {"message", msg}});
        };
        tick(0, j.key);
        QString path = dispatch(j, ctl, tick);
        check(!path.isEmpty() && QFileInfo(path).isFile(), "未返回成果文件");
        event["path"] = path;
        event["state"] = "完成";
      } catch (const std::exception &e) {
        event["state"] = ctl.stop ? "已取消" : "失败";
        event["error"] = QString::fromUtf8(e.what());
      } catch (...) {
        event["state"] = "失败";
        event["error"] = "未知异常";
      }
    }
    event["elapsedMs"] = double(elapsed.elapsed());
    last = event.value("path").toString();
    results.append(event);
    notify(i, event);
  }
  return results;
}
} // namespace pipeline7
