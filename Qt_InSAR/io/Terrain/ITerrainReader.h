#pragma once
#include "algorithms/Terrain/TerrainRaster.h"
#include <QDir>
#include <QJsonArray>

namespace terrain {
struct Identification {
    QString reader="generic",tile,format;
    QJsonObject spec,qualityLayers;
    QStringList passed,errors,assets,hints;
    QStringList compatible;
    QString status(const QString& user={})const{
        if(!matched())return candidate()?"conflict":"generic";
        if(reader=="ASF")return spec["heightEvidence"].toObject()["completed"].toBool()?"asfLog":"asfCandidate";
        if(compatible.contains(user))return "user";
        if(inferred())return "inferred";
        return hints.isEmpty()?"structure":"candidate";
    }
    QString confidence(const QString& user={})const{
        auto s=status(user);
        if(s=="asfLog")return "场景匹配，日志记录已改正";
        if(s=="asfCandidate")return "ASF 候选，转换历史需核实";
        if(s=="user")return "用户指定 · "+user+"（来源未核实）";
        if(s=="candidate")return "目录提示，来源待核实";
        if(s=="structure")return "仅结构匹配";
        if(s=="inferred")return "规范推断，来源未核实";
        return s=="conflict"?"识别冲突":"通用栅格";
    }
    bool candidate()const{return reader!="generic";}
    bool matched()const{return candidate() && errors.isEmpty() && !spec.isEmpty();}
    QString model()const{return spec.value("model").toString();}
    bool inferred()const{return matched()&&!model().isEmpty();}
    QString title()const{return spec.value("name").toString()+" · "+format+" · "+tile;}
    QJsonObject json(const QString& user={})const{
        return {{"qualityLayers",qualityLayers},{"reader",reader},{"tile",tile},{"format",format},{"specification",spec},
                {"status",status(user)},{"userProduct",compatible.contains(user)?user:QString()},
                {"structureMatched",matched()},{"sourceVerified",false},
                {"compatibleProducts",QJsonArray::fromStringList(compatible)},
                {"directoryEvidence",QJsonArray::fromStringList(hints)},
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
