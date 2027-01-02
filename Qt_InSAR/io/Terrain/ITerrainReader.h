#pragma once
#include "algorithms/Terrain/TerrainRaster.h"
#include <QDir>
#include <QJsonArray>

namespace terrain {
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
