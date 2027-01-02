#pragma once
#include "domain/params/FilterUnwrapParams.h"
#include "domain/params/GeocodingParams.h"
#include "domain/params/InterferogramParams.h"
#include <QJsonObject>

namespace parameters {
inline QJsonObject defaultsFor(const QString &key) {
    bool alos = key.startsWith("ALOS1/");
    QJsonObject defaults{{"range", alos ? 1 : 20},
                         {"azimuth", alos ? 5 : 4},
                         {"height", 1500},
                         {"radius", 48},
                         {"alpha", .6},
                         {"threshold", .30},
                         {"window", 32},
                         {"looks", alos ? 10. : 23.8},
                         {"autoLooks", false},
                         {"minArea", 100},
                         {"maxRegions", 4096},
                         {"workers", 16},
                         {"halo", 128},
                         {"cost", 300},
                         {"power", true},
                         {"multi", true},
                         {"slope", true},
                         {"adaptive", true},
                         {"grid", 0},
                         {"amplitude", false},
                         {"interpolate", false},
                         {"mcf", false},
                         {"diagnostics", false},
                         {"qualityBands", false},
                         {"grade", 2}};
    return defaults;
}
inline GeocodingParams geocoding(const QString &phase, bool interpolate) {
    GeocodingParams p;
    p.radarPhase = phase;
    if (interpolate) p.phaseSampling = GeocodingParams::PhaseSampling::ComponentBilinear;
    return p;
}
inline void multilook(InterferogramParams &p, const QJsonObject &o) {
    p.rangeLooks = o["range"].toInt(p.rangeLooks);
    p.azimuthLooks = o["azimuth"].toInt(p.azimuthLooks);
}
// Fields not represented by a step retain the professional dialog settings.
inline void filter(FilterParams &p, const QJsonObject &o) {
    p.goldsteinAlpha=o["alpha"].toDouble(p.goldsteinAlpha);
    p.goldsteinWindowSize=o["window"].toInt(p.goldsteinWindowSize);
    p.coherenceThreshold=o["threshold"].toDouble(p.coherenceThreshold);
}
inline void unwrap(UnwrappingParams &p, const QJsonObject &o) {
    p.looks=o["looks"].toDouble(p.looks);
    p.coherenceThreshold=o["threshold"].toDouble(p.coherenceThreshold);
    p.minRegionSize=o["minArea"].toInt(p.minRegionSize);
    p.mcf=o["mcf"].toBool(p.mcf);
    p.diagnostics=o["diagnostics"].toBool(p.diagnostics);
}
inline QJsonObject options(const UnwrappingParams &p) {
    return {{"threshold",p.coherenceThreshold},{"looks",p.looks},
            {"minArea",p.minRegionSize},{"mcf",p.mcf},{"diagnostics",p.diagnostics}};
}
inline void commonAlos(const QJsonObject &o,double &alpha,int &window,
                       double &threshold,double &looks,int &area) {
    alpha=o["alpha"].toDouble(alpha);
    window=o["window"].toInt(window);
    threshold=o["threshold"].toDouble(threshold);
    looks=o["looks"].toDouble(looks);
    area=o["minArea"].toInt(area);
}
} // namespace parameters
