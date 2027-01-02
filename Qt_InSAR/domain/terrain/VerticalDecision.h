#pragma once
#include "domain/terrain/TerrainMetadata.h"
#include "domain/terrain/GeoidModels.h"

namespace terrain {
// Evidence describes the delivered raster. A recommendation never proves provenance.
struct VerticalDecision {
    QString original="unknown",delivery="unknown",basis="unknown",problem;
    bool locked=false,metric=false,orthometric=false;
    static VerticalDecision resolve(const Metadata& m,const Identification& id){
        VerticalDecision d;
        const auto& h=m.evidence;
        d.locked=h.protectedHeight();d.orthometric=h.orthometric&&m.verticalCode!="5737";
        d.metric=d.locked||id.inferred();
        if(h.source=="GLO-30"||h.source=="GLO-90")d.original="EGM2008";
        if(id.inferred())d.original=id.model();
        QString file=m.verticalCode=="5773"?"EGM96":m.verticalCode=="3855"?"EGM2008":
            m.verticalCode=="5737"?"normal":m.vertical=="3D / ellipsoidal"?"ellipsoid":"";
        if(h.conflict()||(id.candidate()&&!id.matched()))d.problem="产品结构或转换历史冲突";
        if(h.completed||h.ellipsoid){
            d.delivery="ellipsoid";d.basis=h.completed?"场景日志":"椭球高声明";
        }else if(!d.locked&&id.inferred()){
            d.delivery=id.model();d.basis="产品规范推断";
        }
        if(!h.declaredModel.isEmpty()){
            if(!file.isEmpty()&&file!=h.declaredModel)d.problem="垂直坐标系与高程声明冲突";
            else file=h.declaredModel;
        }
        if(h.ellipsoid&&!h.completed&&id.inferred())d.problem="产品规范与椭球高声明冲突，请核实转换历史";
        if(!file.isEmpty()){
            if((d.delivery!="unknown"&&file!=d.delivery)||(d.locked&&file!="ellipsoid"))
                d.problem="文件垂直基准与产品或转换历史冲突";
            else if(d.delivery=="unknown"){d.delivery=file;d.basis="文件垂直声明";}
        }
        if(h.orthometric&&d.delivery=="ellipsoid")d.problem="正高与椭球高声明冲突";
        if(d.metric&&!m.unit.trimmed().isEmpty()&&!QStringList{"m","metre","meter","meters","metres","米"}.contains(m.unit.trimmed().toLower()))
            d.problem="产品要求米，波段单位不符";
        if(!d.problem.isEmpty()){d.delivery="unknown";d.basis="证据冲突";}
        return d;
    }
    bool accepts(const TerrainProfile& p)const{
        if(p.datum=="unknown")return true;
        return problem.isEmpty()&&(!orthometric||p.datum=="EGM96"||p.datum=="EGM2008")&&(!metric||p.metres==1)&&
            (!locked||(p.datum=="ellipsoid"&&p.grid.isEmpty()))&&
            (delivery=="unknown"||p.datum==delivery);
    }
    QJsonObject record(const TerrainProfile& p,const QString& digest)const{
        QString source=digest.isEmpty()?"none":"custom";
        for(const auto& e:GeoidModels::entries())
            if(digest==QString::fromLatin1(e.digest))source=e.gtx?"referenceGTX":"referenceGTiff";
        return {{"version",1},{"original",original},{"delivery",delivery},{"basis",basis},
            {"input",p.datum},{"target3DEPSG",4979},{"gridSource",source},{"gridSha256",digest},
            {"gridBlocked",locked||p.gridBlocked},{"conflict",problem}};
    }
};
}
