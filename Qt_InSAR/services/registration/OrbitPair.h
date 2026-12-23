#pragma once
#include "auxdata/Orbit.h"
#include "auxdata/Settings.h"
#include "dataaccess/annotation/SlcAnnotation.h"
#include "domain/OrbitInfo.h"
#include <QEventLoop>
#include <QJsonObject>
#include <QTimer>
#include <atomic>
#include <stdexcept>

namespace orbitpair {
using Logger = std::function<void(QString)>;
struct Input {
    auxdata::Scene scene;
    QString product;
    QList<OrbitStateVector> annotation;
};
inline auxdata::Scene sceneFor(const QMap<QString, SlcAnnotation> &annotations) {
    auxdata::Scene scene;
    for (const auto &ann : annotations) {
        const auto &id = ann.identity;
        if (id.missionId.isEmpty() || (!scene.mission.isEmpty() && scene.mission != id.missionId) ||
            !id.startTime.isValid() || id.stopTime <= id.startTime)
            return {};
        scene.mission = id.missionId;
        if (!scene.start.isValid() || scene.start > id.startTime)
            scene.start = id.startTime;
        if (!scene.stop.isValid() || scene.stop < id.stopTime)
            scene.stop = id.stopTime;
    }
    return scene;
}
struct Arc {
    QString file;
    QList<OrbitStateVector> vectors;
    QJsonObject audit;
};
inline void applyArc(SlcAnnotation &a, const Arc &arc) {
    if (arc.file.isEmpty())
        return;
    a.orbitList.clear();
    for (const auto &v : arc.vectors)
        a.orbitList.append(OrbitVector{v.subMsUs, v.utcTime, v.relativeTime, v.x, v.y, v.z, v.vx, v.vy,
                                       v.vz, "Earth Fixed"});
}
struct Pair {
    Arc master, slave;
    QString source;
};
inline void check(bool ok, QString why) {
    if (!ok)
        throw std::runtime_error(why.toUtf8().constData());
}
// Only invoked on the registration worker, with an event dispatcher for Qt Network.
inline auxdata::Result fetch(const Input &in, const auxdata::Settings &settings, bool res,
                             const std::atomic_bool &cancel, const Logger &log) {
    check(!cancel, "任务已取消");
    auxdata::Request req;
    req.scene = in.scene;
    req.cache = settings.cache;
    req.resOnly = res;
    req.mode = settings.offline ? auxdata::Mode::LocalOnly : auxdata::Mode::Automatic;
    QString legacy = qEnvironmentVariable("INSAR_POEORB_DIR");
    if (!res && !legacy.isEmpty())
        req.localFolders << legacy;
    req.localFolders << QFileInfo(in.product).dir().filePath(res ? "RESORB" : "POEORB");
    auxdata::OrbitManager manager;
    auxdata::Result out;
    bool done = false;
    QEventLoop loop;
    QTimer timer;
    QObject::connect(&manager, &auxdata::OrbitManager::log, &loop, log);
    QObject::connect(&manager, &auxdata::OrbitManager::finished, &loop,
                     [&](const auxdata::Result &result) {
                         out = result;
                         done = true;
                         loop.quit();
                     });
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (cancel)
            manager.cancel();
    });
    timer.start(150);
    manager.resolve(req);
    if (!done)
        loop.exec();
    check(!cancel && done, "轨道获取已取消");
    return out;
}
inline Arc arc(const auxdata::Result &r) {
    Arc a;
    a.file = r.file;
    for (const auto &v : r.arc) {
        double dt = r.arc.first().utc.msecsTo(v.utc) * .001;
        a.vectors.append(OrbitStateVector{v.utc, dt, v.x, v.y, v.z, v.vx, v.vy, v.vz, 0});
    }
    check(a.vectors.size() >= 8, "轨道插值样本不足");
    a.audit = {{"type", r.type},
               {"origin", r.source},
               {"file", r.file},
               {"sha256", r.sha256},
               {"fileStates", r.states},
               {"usedStates", a.vectors.size()},
               {"validFrom", r.begin.toString(Qt::ISODate)},
               {"validTo", r.end.toString(Qt::ISODate)},
               {"verified", true}};
    return a;
}
inline Pair resolve(const Input &m, const Input &s, const auxdata::Settings &settings,
                    const std::atomic_bool &cancel, const Logger &log) {
    check(m.scene.valid() && s.scene.valid(), "缺少有效的 Sentinel-1 采集时间或卫星标识");
    QString reason;
    for (bool res : {false, true}) {
        if (res && !settings.res)
            break;
        QString type = res ? "RESORB" : "POEORB";
        auto get = [&](const Input &i, QString role) {
            log(role + " " + type + " " + i.scene.mission + " " + i.scene.start.toString(Qt::ISODate));
            auto r = fetch(i, settings, res, cancel, log);
            log(role + " " + r.message + " " + r.source + " " + r.file);
            if (!r.success)
                reason += role + " " + type + " " + r.message + " ";
            return r;
        };
        auto a = get(m, "主影像"), b = get(s, "辅影像");
        if (a.success && b.success) {
            auto pair = Pair{arc(a), arc(b), res ? "restituted" : "precise"};
            if (res) {
                log("警告：主辅均使用 RESORB，" + reason);
                pair.master.audit["fallbackReason"] = reason;
                pair.slave.audit["fallbackReason"] = reason;
            }
            return pair;
        }
    }
    check(settings.annotation, reason + "轨道未成对，已停止。请检查轨道设置、网络或本地缓存。");
    log("警告：主辅均回退产品内置轨道。" + reason);
    auto fallback = [&](const Input &i) {
        const auto &v = i.annotation;
        check(v.size() >= 2 && v.first().utcTime <= i.scene.start && v.last().utcTime >= i.scene.stop,
              "产品内置轨道覆盖不足");
        for (int k = 1; k < v.size(); ++k)
            check(v[k].utcTime > v[k - 1].utcTime, "产品内置轨道时间异常");
        return Arc{{},
                   v,
                   {{"type", "Annotation"},
                    {"origin", "产品内置"},
                    {"verified", false},
                    {"usedStates", v.size()},
                    {"fallbackReason", reason}}};
    };
    return {fallback(m), fallback(s), "annotation"};
}
} // namespace orbitpair
