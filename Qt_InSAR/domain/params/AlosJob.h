#pragma once
#include <QRect>
#include <QString>

namespace alosflow {
struct Job {
  bool autoLooks = false, qualityBands = false;
  int task = 0, rangeLooks = 1, azLooks = 1;
  QString geoid, basePath;
  QString a, b, parent, dem, pol = "HH";
  QRect roi;
  int componentCost = 300;
  bool terrainSlope = true, multi = true;
  bool strictPower = false;
  bool adaptiveFilter = true, powerCoherence = true;
  int filterGrid = 0; // 0 inherit IFG looks, 1 native, 2 1x5, 3 2x10
  bool manual = false, fullScene = false;
  int radius = 48;
  QPoint seed;
  double height = 0, alpha = .6, threshold = .30, looks = 10;
  int patch = 32, tile = 0, minArea = 100, maxRegions = 4096, halo = 128,
      workers = 16;
};
} // namespace alosflow
