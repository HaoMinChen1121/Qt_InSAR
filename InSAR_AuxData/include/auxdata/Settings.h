#pragma once
#include <QDir>
#include <QSettings>
#include <QStandardPaths>
namespace auxdata {
struct Settings {
    QString cache;
    bool offline = false, res = false, annotation = false;
    static Settings load() {
        QSettings s("Qt_InSAR", "OrbitService");
        const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        return {s.value("cache", QDir(base).filePath("Qt_InSAR/AuxData/Orbits/Sentinel-1")).toString(),
                s.value("offline", false).toBool(), s.value("res", false).toBool(),
                s.value("annotation", false).toBool()};
    }
    void save() const {
        QSettings s("Qt_InSAR", "OrbitService");
        s.setValue("cache", cache);
        s.setValue("offline", offline);
        s.setValue("res", res);
        s.setValue("annotation", annotation);
    }
};
} // namespace auxdata
