#pragma once
#include "domain/params/RegionOptions.h"

namespace los {
struct Options {
    QString input,output,asfPhase,asfLos;
    QJsonObject obs;
    QRect roi;
    int grade=2;
    double limit=0;
    QString dem76,delay76,coherence76;
    int mode76=0;
    QVector<QRect> areas76;
};
inline void applyOptions(Options &o, const QJsonObject &v) {
    if (v.contains("roi")) o.roi = parameters::region(v["roi"]);
    o.mode76 = v["referenceMode"].toInt(o.mode76);
    o.grade = v["grade"].toInt(o.grade);
    o.limit = v["limit"].toDouble(o.limit);
    o.coherence76 = v["coherenceFile"].toString(o.coherence76);
    o.delay76 = v["delayFile"].toString(o.delay76);
    o.dem76 = v["dem"].toString(o.dem76);
    o.asfPhase = v["asfPhase"].toString(o.asfPhase);
    o.asfLos = v["asfLos"].toString(o.asfLos);
    if (v.contains("areas")) {
        o.areas76.clear();
        for (const auto &box : v["areas"].toArray())
            o.areas76.append(parameters::region(box));
    }
}
} // namespace los
