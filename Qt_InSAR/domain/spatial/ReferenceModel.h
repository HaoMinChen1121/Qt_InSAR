#pragma once
#include "domain/spatial/SpatialReference.h"
#include <QStringList>
#include <ogr_spatialref.h>
#include <cmath>

namespace spatial {
enum class Role { Product, Project, Canvas, Calculation };
enum class Location { None, Affine, Gcp, Radar, Pixel };
enum class State { Missing, Invalid, Unsupported, Defined };
enum class Kind { Unknown, Geographic, Projected, Geocentric };
enum class Origin { Unknown, Dataset, User, Inherited, Task };

struct ReferenceModel {
    SpatialReference declaration;
    Role role=Role::Product;
    Location location=Location::None;
    Origin origin=Origin::Unknown;
    State state=State::Missing;
    Kind kind=Kind::Unknown;
    QString authority, axes, mapping, unit;
    double unitToSI=0; // radians for angular axes, metres for linear axes
    int dimensions=0;
    bool compound=false, hasArea=false;
    double west=0,south=0,east=0,north=0;
    bool horizontal() const {
        return state==State::Defined && (kind==Kind::Projected || kind==Kind::Geographic);
    }
    // Metadata only. No permission to transform or to apply height corrections.
    static ReferenceModel describe(const OGRSpatialReference* source,Role role,Origin origin,Location location=Location::None){
        ReferenceModel r;
        r.role=role;r.origin=origin;r.location=location;
        if(!source || source->IsEmpty())return r;
        OGRSpatialReference s(*source);
        r.state=State::Invalid;
        char* raw=nullptr;
        const char* options[]={"FORMAT=WKT2_2019",nullptr};
        const auto status=s.exportToWkt(&raw,options);
        if(raw)r.declaration.nativeWkt=QString::fromUtf8(raw);
        CPLFree(raw);
        if(status!=OGRERR_NONE || r.declaration.nativeWkt.isEmpty())return r;
        r.declaration.epoch=s.GetCoordinateEpoch();
        if(s.Validate()!=OGRERR_NONE || !std::isfinite(r.declaration.epoch))return r;
        auto text=[](const char* p){return p?QString::fromUtf8(p):QString();};
        r.dimensions=s.GetAxesCount();
        r.compound=s.IsCompound();
        r.hasArea=s.GetAreaOfUse(&r.west,&r.south,&r.east,&r.north,nullptr);
        s.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        QStringList names,order;
        for(int i=0;i<r.dimensions;++i){
            OGRAxisOrientation direction=OAO_Other;
            names<<text(s.GetAxis(nullptr,i,&direction));
        }
        for(int i:s.GetDataAxisToSRSAxisMapping())order<<QString::number(i);
        r.axes=names.join(" / ");r.mapping=order.join(", ");
        r.state=State::Unsupported;
        if(r.compound){
            r.declaration.verticalName=text(s.GetAttrValue("VERT_CS"));
            r.declaration.verticalCode=text(s.GetAuthorityCode("VERT_CS"));
            if(s.StripVertical()!=OGRERR_NONE)return r;
        }
        if(s.IsGeocentric())r.kind=Kind::Geocentric;
        else if(s.IsProjected())r.kind=Kind::Projected;
        else if(s.IsGeographic())r.kind=Kind::Geographic;
        else return r;
        const auto code=text(s.GetAuthorityCode(nullptr));
        if(!code.isEmpty())r.authority=text(s.GetAuthorityName(nullptr))+":"+code;
        const char* unitName=nullptr;
        r.unitToSI=r.kind==Kind::Geographic?s.GetAngularUnits(&unitName):s.GetLinearUnits(&unitName);
        r.unit=text(unitName);
        if(r.kind!=Kind::Geocentric){
            r.declaration.horizontal=text(s.GetName());
            r.declaration.horizontalUnit=r.unit;
        }
        if(std::isfinite(r.unitToSI)&&r.unitToSI>0)r.state=State::Defined;
        return r;
    }
    static ReferenceModel fromWkt(const QString& wkt,Role role,Origin origin,Location location=Location::None){
        OGRSpatialReference s;
        if(!wkt.trimmed().isEmpty() && s.importFromWkt(wkt.toUtf8().constData())!=OGRERR_NONE){
            auto r=describe(nullptr,role,origin,location);
            r.state=State::Invalid;r.declaration.nativeWkt=wkt;
            return r;
        }
        return describe(&s,role,origin,location);
    }
};
}
