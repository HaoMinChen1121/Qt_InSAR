#pragma once
#include "domain/params/RegionOptions.h"
#include "domain/params/RegistrationParams.h"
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
                         {"grade", 2},
                         {"gridMode", "auto"}, {"flatEarth", true}, {"phaseAlign", true},
                         {"visualization", true}, {"legacyPerIw", false}, {"azimuthRamp", true},
                         {"prefilter", true}, {"saveComplex", true}, {"snaphu", true},
                         {"concentration", .8}, {"center", false}, {"referenceMode", 0},
                         {"limit", 0.0}};
    return defaults;
}
inline GeocodingParams geocoding(const QString &phase, bool interpolate) {
    GeocodingParams p;
    p.radarPhase = phase;
    if (interpolate) p.phaseSampling = GeocodingParams::PhaseSampling::ComponentBilinear;
    return p;
}
inline void registration(RegistrationParams &p, const QJsonObject &o) {
    p.useAutomaticIwRegistration();
    p.outputPrefix = o["prefix"].toString(p.outputPrefix);
    p.demPath = o["dem"].toString(p.demPath);
}
inline void multilook(InterferogramParams &p, const QJsonObject &o) {
    p.rangeLooks = o["range"].toInt(p.rangeLooks);
    p.azimuthLooks = o["azimuth"].toInt(p.azimuthLooks);
}
inline void interferogram(InterferogramParams &p, const QJsonObject &o) {
    multilook(p, o);
    p.outputPrefix = o["prefix"].toString(p.outputPrefix);
    p.gridMode = o["gridMode"].toString(p.gridMode);
    p.gridReference = o["gridReference"].toString(p.gridReference);
    p.gridEpsg = o["epsg"].toInt(p.gridEpsg);
    if (o.contains("swaths")) {
        p.gridSwaths.clear();
        for (auto v : o["swaths"].toArray()) p.gridSwaths << v.toString();
        if (p.gridSwaths.size() == 3) p.gridSwaths.clear();
    }
    p.enableFlatEarth = o["flatEarth"].toBool(p.enableFlatEarth);
    p.phaseAlign = o["phaseAlign"].toBool(p.phaseAlign);
    p.enableAzimuthRampCorrection = o["azimuthRamp"].toBool(p.enableAzimuthRampCorrection);
    p.legacyPerIwOutputs = o["legacyPerIw"].toBool(p.legacyPerIwOutputs);
    p.enableVisualization = o["visualization"].toBool(p.enableVisualization);
    p.prefilter = o["prefilter"].toBool(p.prefilter);
}
// Fields not represented by a step retain the professional dialog settings.
inline void filter(FilterParams &p, const QJsonObject &o) {
    p.saveComplex = o["saveComplex"].toBool(p.saveComplex);
    if (o.contains("roi")) p.rifgWindow = region(o["roi"]);
    if (o.contains("looksRoi")) p.looksWindow = region(o["looksRoi"]);
    p.rifgAmplitude = o["amplitude"].toBool(p.rifgAmplitude);
    p.goldsteinAlpha=o["alpha"].toDouble(p.goldsteinAlpha);
    p.goldsteinWindowSize=o["window"].toInt(p.goldsteinWindowSize);
    p.coherenceThreshold=o["threshold"].toDouble(p.coherenceThreshold);
}
inline void unwrap(UnwrappingParams &p, const QJsonObject &o) {
    p.snaphu = o["snaphu"].toBool(p.snaphu);
    p.concentrationThreshold = o["concentration"].toDouble(p.concentrationThreshold);
    p.maskPath = o["mask"].toString(p.maskPath);
    p.looks=o["looks"].toDouble(p.looks);
    p.coherenceThreshold=o["threshold"].toDouble(p.coherenceThreshold);
    p.minRegionSize=o["minArea"].toInt(p.minRegionSize);
    p.mcf=o["mcf"].toBool(p.mcf);
    p.diagnostics=o["diagnostics"].toBool(p.diagnostics);
}
inline QJsonObject options(const UnwrappingParams &p) {
    QJsonObject result{{"threshold",p.coherenceThreshold},{"looks",p.looks},
            {"minArea",p.minRegionSize},{"mcf",p.mcf},{"diagnostics",p.diagnostics}};
    if (!p.snaphu) {
        result["snaphu"] = false;
        result["concentration"] = p.concentrationThreshold;
    }
    if (!p.maskPath.isEmpty()) result["mask"] = p.maskPath;
    return result;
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
