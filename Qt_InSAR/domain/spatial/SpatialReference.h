#pragma once
#include <QString>
#include <QJsonObject>

namespace spatial {
struct SpatialReference {
    QString nativeWkt, horizontal, horizontalUnit, verticalName, verticalCode;
    double epoch=0; // GDAL returns zero when no coordinate epoch is provided.
    QJsonObject json() const {
        QJsonObject o{{"wkt2",nativeWkt},{"horizontal",horizontal},{"xyUnit",horizontalUnit},
                      {"vertical",verticalName},{"verticalEPSG",verticalCode},
                      {"samplingOrder","traditionalGIS"}};
        if(epoch>0)o["coordinateEpoch"]=epoch;
        return o;
    }
};
}
