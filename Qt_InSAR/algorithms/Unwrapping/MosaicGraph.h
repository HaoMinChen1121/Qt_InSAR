#pragma once
#include <QtGlobal>
#include <cmath>
#include <algorithm>
#include <map>
#include <vector>
namespace sceneUnwrap {
namespace mosaic {
constexpr double tau = 6.283185307179586;
inline double workScore(double pixels, double cells, double residues) {
  return pixels + 5. * std::max(0., pixels - cells) +
         180. * residues * (1. + 50. * residues / std::max(1., cells));
}
struct Vote {
  int n = 0, agree = 0, cycles = 0;
  std::map<int, int> bins;
  std::map<int, int> confidence;
  int weight = 0;
  double priority() const {
    if (!weight)
      return agree;
    auto it = confidence.find(cycles);
    if (it == confidence.end())
      return 0;
    return double(it->second) * it->second / weight;
  }
  void add(double d, int strength = 0) {
    weight += strength;
    ++n;
    if (!std::isfinite(d) || std::abs(d) > 1e8)
      return;
    int k = int(std::round(d / tau));
    if (std::abs(d - tau * k) > .05)
      return;
    if (strength)
      confidence[k] += strength;
    int v = ++bins[k];
    if (v > agree) {
      agree = v;
      cycles = k;
    }
  }
  bool supportsPath(qint64 expected) const {
    if (expected < -100000000 || expected > 100000000)
      return false;
    auto b = bins.find(int(expected)), w = confidence.find(int(expected)),
         peak = confidence.find(cycles);
    return b != bins.end() && b->second >= 16 && 10LL * b->second >= n &&
           w != confidence.end() && peak != confidence.end() &&
           w->second > peak->second;
  }
  bool strong() const { return n >= 16 && agree >= .8 * n; }
};
struct Edge {
  int a, b;
  Vote vote;
};
// Weighted union-find. delta is the correction (cycles) relative to the parent.
struct Graph {
  struct Node {
    int parent, rank = 0;
    qint64 delta = 0;
  };
  std::vector<Node> nodes;
  std::map<std::pair<int, unsigned>, int> ids;
  int id(int t, unsigned cc) {
    auto key = std::make_pair(t, cc);
    auto p = ids.emplace(key, int(nodes.size()));
    if (p.second)
      nodes.push_back({p.first->second});
    return p.first->second;
  }
  int root(int i) {
    auto &n = nodes[i];
    int p = n.parent;
    if (p != i) {
      n.parent = root(p);
      n.delta += nodes[p].delta;
    }
    return n.parent;
  }
  // correction(b) - correction(a) = round((raw(a) - raw(b))/tau)
  bool link(int a, int b, int k) {
    int u = root(a), v = root(b);
    qint64 d = k + nodes[a].delta - nodes[b].delta;
    if (u == v)
      return d == 0;
    if (nodes[u].rank < nodes[v].rank) {
      std::swap(u, v);
      d = -d;
    }
    nodes[v].parent = u;
    nodes[v].delta = d;
    if (nodes[u].rank == nodes[v].rank)
      ++nodes[u].rank;
    return true;
  }
};
}
}
