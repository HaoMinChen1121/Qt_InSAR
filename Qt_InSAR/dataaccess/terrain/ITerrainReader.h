#pragma once
#include "algorithms/TerrainGrid.h"
#include <QDir>
#include <QJsonArray>

namespace terrain {
struct Identification {
    QString reader="generic",tile,format;
    QJsonObject spec;
    QStringList passed,errors,assets;
    bool candidate()const{return reader!="generic";}
    bool matched()const{return candidate() && errors.isEmpty() && !spec.isEmpty();}
    QString model()const{return spec.value("model").toString();}
    bool inferred()const{return matched()&&!model().isEmpty();}
    QString title()const{return spec.value("name").toString()+" · "+format+" · "+tile;}
    QJsonObject json()const{
        return {{"reader",reader},{"tile",tile},{"format",format},{"specification",spec},
                {"status",inferred()?"inferred":matched()?"structure":candidate()?"conflict":"generic"},
                {"checks",QJsonArray::fromStringList(passed)},{"conflicts",QJsonArray::fromStringList(errors)},
                {"relatedFiles",QJsonArray::fromStringList(assets)}};
    }
};
class ITerrainReader {
public:
    virtual ~ITerrainReader()=default;
    virtual bool accepts(const QFileInfo& file)const=0;
    virtual Identification identify(const QFileInfo& file,const Metadata& m)const=0;
};
class GenericTerrainReader final:public ITerrainReader {
public:
    bool accepts(const QFileInfo&)const override{return true;}
    Identification identify(const QFileInfo&,const Metadata&)const override{return {};}
};
}
