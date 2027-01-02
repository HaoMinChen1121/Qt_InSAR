#pragma once
#include "workflow/DependencyResolver.h"
#include <QVector>
namespace pipeline7 {
// Return an independent batch. A malformed template must not mutate the queue.
inline QVector<Request> expandInputs(const QVector<Request> &jobs, int row,
                                     const QStringList &files, bool chain) {
  check(row >= 0 && row < jobs.size(), "请选择模板行");
  const bool pair = registry().value(jobs[row].key).pair;
  if (pair)
    check(QDir::isAbsolutePath(jobs[row].input), "批量双景请先指定固定主景");
  int end = row + 1;
  if (chain) {
    check(!dependsOnPrevious(jobs[row]), "请选择流程首行");
    while (end < jobs.size() && dependsOnPrevious(jobs[end]))
      ++end;
  }
  QVector<Request> more;
  for (const auto &file : files) {
    for (int i = row; i < end; ++i) {
      auto j = jobs[i];
      if (i == row) {
        if (pair) {
          check(QDir::cleanPath(j.input) != QDir::cleanPath(file), "主景与辅景不能相同");
          j.secondary = file;
        } else j.input = file;
      }
      j.validate(i > row);
      more.append(j);
    }
  }
  return more;
}
} // namespace pipeline7
