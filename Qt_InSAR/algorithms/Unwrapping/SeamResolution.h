#pragma once
#include "algorithms/Unwrapping/MosaicGraph.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
namespace sceneUnwrap::mosaic {
struct SeamReport {
  QJsonArray seam, conflictDetails, weakDetails;
  int reconciled = 0, weak = 0, conflicts = 0;
  double disagreement = 0, samples = 0;
};

inline SeamReport resolveSeams(Graph &graph, std::vector<Edge> &edges,
                               const std::vector<QRect> &extents, bool reviewPaths) {
  SeamReport result;
  std::stable_sort(edges.begin(), edges.end(),
                   [](const Edge &a, const Edge &b) {
                     return a.vote.priority() > b.vote.priority();
                   });
  auto &seam = result.seam;
  auto &conflictDetails = result.conflictDetails;
  auto &weakDetails = result.weakDetails;
  auto &reconciled = result.reconciled;
  auto &weak = result.weak;
  auto &conflicts = result.conflicts;
  auto &disagreement = result.disagreement;
  auto &samples = result.samples;
  std::vector<std::pair<int, unsigned>> labels(graph.ids.size());
  for (auto &p : graph.ids)
    labels[p.second] = p.first;
  for (auto &e : edges) {
    bool ok = e.vote.strong();
    bool linked = ok && graph.link(e.a, e.b, e.vote.cycles);
    int applied = e.vote.cycles;
    if (ok && !linked && reviewPaths) {
      auto expected = graph.nodes[e.b].delta - graph.nodes[e.a].delta;
      auto &v = e.vote;
      bool consistent = v.supportsPath(expected);
      int support = std::abs(expected) <= 100000000 ? v.bins[int(expected)] : 0;
      if (consistent) {
        applied = int(expected);
        linked = true;
        ++reconciled;
      }
      conflictDetails.append(QJsonObject{{"taskA", labels[e.a].first + 1},
                                         {"taskB", labels[e.b].first + 1},
                                         {"idA", double(labels[e.a].second)},
                                         {"idB", double(labels[e.b].second)},
                                         {"observed", v.cycles},
                                         {"path", double(expected)},
                                         {"pathVotes", support},
                                         {"samples", v.n},
                                         {"resolved", consistent}});
    }
    if (!ok && reviewPaths) {
      int a = labels[e.a].first, b = labels[e.b].first;
      auto r = extents[a].intersected(extents[b]);
      weakDetails.append(QJsonObject{
          {"taskA", a + 1},
          {"taskB", b + 1},
          {"labelA", double(labels[e.a].second)},
          {"labelB", double(labels[e.b].second)},
          {"samples", e.vote.n},
          {"agree", e.vote.agree},
          {"reason", e.vote.n < 16 ? "fewSamples" : "mixedCycles"},
          {"intersection", QJsonArray{r.x(), r.y(), r.width(), r.height()}}});
    }
    weak += !ok;
    conflicts += ok && !linked;
    samples += e.vote.n;
    disagreement +=
        e.vote.n -
        (applied == e.vote.cycles ? e.vote.agree : e.vote.bins[applied]);
    if (seam.size() < 2048)
      seam.append(QJsonObject{{"a", labels[e.a].first},
                              {"b", labels[e.b].first},
                              {"componentA", double(labels[e.a].second)},
                              {"componentB", double(labels[e.b].second)},
                              {"samples", e.vote.n},
                              {"agree", applied == e.vote.cycles
                                            ? e.vote.agree
                                            : e.vote.bins[applied]},
                              {"cycles", applied},
                              {"accepted", linked}});
  }
  return result;
}
} // namespace sceneUnwrap::mosaic
