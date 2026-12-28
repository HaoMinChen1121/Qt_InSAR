#pragma once
#include <QString>
#include <QJsonObject>

namespace terrain {
// Offline product definitions. Revision identifies the local rule set, not a tile release.
struct ProductSpec {
    QString code, name;
    int latitudeIntervals;
    int longitudeIntervals(int south)const{
        int a=south<0?-south-1:south;
        if(a<50)return latitudeIntervals;
        if(a<60)return latitudeIntervals*2/3;
        if(a<70)return latitudeIntervals/2;
        if(a<80)return latitudeIntervals/3;
        if(a<85)return latitudeIntervals/5;
        return latitudeIntervals/10;
    }
    QJsonObject json()const{
        return {{"ruleVersion","6.6.2.3"},{"name",name},{"spacingCode",code},
                {"latitudeArcSeconds",3600/latitudeIntervals},{"surface","DSM"},
                {"provider","Copernicus"},{"base","WorldDEM"},{"horizontalEPSG",4326},
                {"heightType","orthometric"},{"model","EGM2008"},{"verticalEPSG",3855},{"unit","m"},
                {"handbook","Copernicus DEM Product Handbook 6.1, 1.2.8.1"},
                {"reference","https://dataspace.copernicus.eu/explore-data/data-collections/copernicus-contributing-missions/collections-description/COP-DEM"},
                {"distributionReference","https://copernicus-dem-30m.s3.amazonaws.com/readme.html"}};
    }
};
inline const ProductSpec* specification(const QString& code){
    static const ProductSpec catalog[]={{"10","Copernicus DEM GLO-30",3600},{"30","Copernicus DEM GLO-90",1200}};
    for(const auto& s:catalog)if(s.code==code)return &s;
    return nullptr;
}
}
