#pragma once
#include "workflow/DependencyResolver.h"
#include <QVector>
namespace pipeline7 {
// Return an independent batch. A malformed template must not mutate the queue.
inline QVector<Request> expandInputs(const QVector<Request> &jobs, int row,
                                     const QStringList &files, bool chain) {
  check(row >= 0 && row < jobs.size(), "请选择模板行");
  check(!registry().value(jobs[row].key).pair, "请选择单输入步骤作为模板");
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
      if (i == row)
        j.input = file;
      j.validate(i > row);
      more.append(j);
    }
  }
  return more;
}
} // namespace pipeline7
