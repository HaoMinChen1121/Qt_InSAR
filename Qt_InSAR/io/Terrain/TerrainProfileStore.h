#pragma once
#include "domain/terrain/TerrainProfile.h"
#include <QSettings>

namespace terrain {
// Preserve the RC3.1 settings group and file identity, including reviewed grids.
struct ProfileStore {
    static bool save(const QString& path, const TerrainProfile& p) {
        QSettings s("Qt_InSAR","Terrain");
        s.beginGroup(TerrainProfile::key(path));
        s.setValue("profile",p.json().toVariantMap());
        s.setValue("reviewedGrid",p.reviewedGrid);
        s.sync();return s.status()==QSettings::NoError;
    }
    static bool load(const QString& path,TerrainProfile& p){
        if(!QFileInfo(path).isFile())return false;
        QSettings s("Qt_InSAR","Terrain");
        s.beginGroup(TerrainProfile::key(path));
        auto m=s.value("profile").toMap();
        if(m.isEmpty())return false;
        p.reviewedGrid=s.value("reviewedGrid").toString();
        p.kind=m["kind"].toString();p.datum=m["verticalDatum"].toString();
        p.metres=m["metresPerUnit"].toDouble();p.grid=m["correctionGrid"].toString();
        p.gridBlocked=m.value("gridBlocked").toBool();
        p.userProduct=m["userProduct"].toString();
        p.source=m["source"].toString();
        return true;
    }
};
}
