#pragma once
#include "domain/terrain/VerticalDecision.h"
#include "domain/spatial/RasterGrid.h"
#include "domain/spatial/SpatialReference.h"
#include "core/Utilities/Version.h"
#include <QUuid>

namespace terrain {
struct TerrainQuality {
    int maskFlags=0;
    bool hasNoData=false;
    QJsonObject json() const {
        return {{"maskFlags",maskFlags},{"hasNoData",hasNoData},{"coverageStatus","notEvaluated"}};
    }
};
struct TerrainProduct {
    QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString path, manifest, digest, gridDigest, identity;
    spatial::RasterGrid grid;
    spatial::SpatialReference reference;
    TerrainProfile profile;
    QJsonObject band, identification, display;
    QString maskDigest;
    TerrainQuality quality;
    VerticalDecision decision;
    QJsonArray history;

    static QString declaredDatum(const spatial::SpatialReference& r){
        if(r.verticalCode=="5773")return "EGM96";
        if(r.verticalCode=="3855")return "EGM2008";
        if(r.verticalCode=="5737")return "normal";
        if(r.verticalName=="3D / ellipsoidal")return "ellipsoid";
        return "unknown";
    }
    bool conflict() const {
        auto d=declaredDatum(reference);
        return d!="unknown" && profile.datum!="unknown" && d!=profile.datum;
    }
    void record(const QString& event){
        auto settings=profile.json();
        settings.remove("correctionGrid");
        history.append(QJsonObject{{"event",event},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                                   {"software",INSAR_VERSION},{"settings",settings},{"gridSha256",gridDigest}});
    }
};
}
