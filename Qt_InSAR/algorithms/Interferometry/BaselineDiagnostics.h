#include "core/Utilities/Version.h"
#pragma once
#include "algorithms/Interferometry/BaselineEstimator.h"
#include "services/Registration/OrbitPair.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <cmath>

namespace baseline641 {
using Map = QMap<QString, SlcAnnotation>;
inline QString utc(QDateTime t) { return t.toUTC().toString(Qt::ISODateWithMs); }
struct Extent {
    QDateTime start, stop;
    double nearM = 0, farM = 0;
    bool valid() const { return start.isValid() && stop >= start && nearM > 0 && farM >= nearM; }
    void add(const Extent &e) {
        if (!e.valid())
            return;
        if (!valid()) {
            *this = e;
            return;
        }
        start = qMin(start, e.start);
        stop = qMax(stop, e.stop);
        nearM = qMin(nearM, e.nearM);
        farM = qMax(farM, e.farM);
    }
    QDateTime mid() const { return start.addMSecs((start.msecsTo(stop) + 1) / 2); }
};
inline Extent coverage(const SlcAnnotation &a, const BurstData &b) {
    if (!b.azimuthTime.isValid() ||
        !(a.rangePixelSpacing > 0 && a.azimuthTimeInterval > 0 && a.slantRangeTime > 0) ||
        b.firstValidSample.size() != a.linesPerBurst || b.lastValidSample.size() != a.linesPerBurst)
        return {};
    int lo = a.samplesPerBurst, hi = -1, first = a.linesPerBurst, last = -1;
    for (int i = 0; i < a.linesPerBurst; ++i) {
        int x = b.firstValidSample[i], y = b.lastValidSample[i];
        if (x == -1 && y == -1)
            continue;
        if (x < 0 || y < x || y >= a.samplesPerBurst)
            return {};
        lo = qMin(lo, x);
        hi = qMax(hi, y);
        first = qMin(first, i);
        last = i;
    }
    if (last < 0)
        return {};
    auto time = [&](int line) {
        return b.azimuthTime.addMSecs(
            qRound64(1000. * line * a.azimuthTimeInterval + qMax(0, b.subMsUs) * .001));
    };
    double r = a.slantRangeTime * 149896229.;
    return {time(first), time(last), r + lo * a.rangePixelSpacing, r + hi * a.rangePixelSpacing};
}
struct Report {
    sar::BaselineResult result;
    QJsonObject json;
    bool save(QString dir) const {
        if (!QDir().mkpath(dir))
            return false;
        QSaveFile f(QDir(dir).filePath("baseline_quality.json"));
        auto bytes = QJsonDocument(json).toJson();
        return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
    }
};
inline Report analyze(const Map &ma, const Map &sa, const orbitpair::Pair &pair) {
    const auto m = orbitpair::sceneFor(ma), s = orbitpair::sceneFor(sa);
    auto center = [](const auxdata::Scene &a) {
        return a.start.addMSecs((a.start.msecsTo(a.stop) + 1) / 2);
    };
    const auto tm = center(m), ts = center(s);
    auto info = [&](const auxdata::Scene &a, const orbitpair::Arc &arc) {
        return QJsonObject{{"mission", a.mission},
                           {"startUTC", utc(a.start)},
                           {"stopUTC", utc(a.stop)},
                           {"centerUTC", utc(center(a))},
                           {"orbit", arc.audit}};
    };
    Report out;
    out.json = {
        {"version", INSAR_VERSION},
        {"master", info(m, pair.master)},
        {"slave", info(s, pair.slave)},
        {"reference", "annotation union midpoint UTC, matched master valid sample envelope, WGS84 h=0 m"},
        {"convention", "LOS_cross_velocity"},
        {"definition",
         "B=slave-master, LOS=master to ground, perpendicular=B dot unit(LOS cross master velocity)"}};
    auto sample = [&](const Extent &e, QDateTime t, sar::BaselineResult &r) {
        QJsonObject obj{{"valid", false}};
        if (!e.valid() || !t.isValid() || !m.valid() || !s.valid()) {
            obj["error"] = "missing valid extent or acquisition time";
            return obj;
        }
        auto seed = ts.addMSecs(tm.msecsTo(t));
        obj["timeUTC"] = utc(t);
        obj["nearM"] = e.nearM;
        obj["farM"] = e.farM;
        obj["centerM"] = (e.nearM + e.farM) * .5;
        r = sar::computeBaseline(pair.master.vectors, pair.slave.vectors, t, seed, e.nearM, e.farM);
        if (!r.valid) {
            obj["error"] = "no common zero-Doppler solution";
            return obj;
        }
        obj["valid"] = true;
        obj["perpendicularM"] = r.perpBaseline;
        obj["parallelM"] = r.parBaseline;
        obj["lengthM"] = r.length;
        obj["slaveZeroDopplerUTC"] = utc(seed.addMSecs(qRound64(r.slaveCorrectionSeconds * 1000)));
        obj["slaveCorrectionS"] = r.slaveCorrectionSeconds;
        return obj;
    };
    QMap<QString, const SlcAnnotation *> selected;
    for (const auto &a : ma) {
        const auto &id = a.identity;
        for (const auto &b : sa)
            if (b.identity.swath == id.swath && b.identity.polarization == id.polarization) {
                if (!selected.contains(id.swath) || id.polarization == "VV" ||
                    (id.polarization == "HH" && selected[id.swath]->identity.polarization != "VV"))
                    selected[id.swath] = &a;
                break;
            }
    }
    Extent scene;
    QJsonArray rows;
    int bad = 0;
    for (auto a : selected) {
        Extent iw;
        QJsonArray bursts;
        double prev = 0, minB = 0, maxB = 0, maxJump = 0;
        int good = 0;
        bool adjacent = false;
        for (const auto &b : a->burstList) {
            auto e = coverage(*a, b);
            iw.add(e);
            sar::BaselineResult r;
            auto row = sample(e, e.mid(), r);
            row["burst"] = bursts.size() + 1;
            if (r.valid) {
                double v = r.perpBaseline;
                if (adjacent) {
                    row["deltaM"] = v - prev;
                    maxJump = qMax(maxJump, std::abs(v - prev));
                }
                minB = good ? qMin(minB, v) : v;
                maxB = good ? qMax(maxB, v) : v;
                prev = v;
                ++good;
            } else
                ++bad;
            adjacent = r.valid;
            bursts.append(row);
        }
        scene.add(iw);
        sar::BaselineResult r;
        auto row = sample(iw, iw.mid(), r);
        if (!r.valid)
            ++bad;
        row["swath"] = a->identity.swath;
        row["polarization"] = a->identity.polarization;
        row["bursts"] = bursts;
        row["validBursts"] = good;
        if (good) {
            row["minPerpM"] = minB;
            row["maxPerpM"] = maxB;
            row["maxAdjacentChangeM"] = maxJump;
        }
        rows.append(row);
    }
    out.json["swaths"] = rows;
    out.json["failedDiagnostics"] = bad;
    auto ref = sample(scene, tm, out.result);
    if (out.result.valid)
        ref["temporalDays"] = out.result.temporalBaseline;
    out.json["scene"] = ref;
    return out;
}
} // namespace baseline641
