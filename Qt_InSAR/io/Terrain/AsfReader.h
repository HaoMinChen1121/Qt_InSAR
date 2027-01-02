#pragma once
#include "io/Terrain/ITerrainReader.h"
namespace terrain {
class AsfReader final:public ITerrainReader {
public:
    bool accepts(const QFileInfo& f)const override{return !HeightEvidence::familyOf(f).isEmpty();}
    Identification identify(const QFileInfo& f,const Metadata& m)const override{
        Identification r;
        const auto& h=m.evidence;
        r.reader="ASF";r.format=h.family;r.tile=h.details.value("产品 ID").toString(h.scene.section('_',-1));
        const auto parts=h.scene.split('_');
        QString caption;
        if(!h.details.isEmpty()&&h.details.contains("规格"))
            caption=h.details["规格"].toString()+" · "+h.details["获取时间 UTC"].toString().left(8);
        else if(h.family=="HyP3 InSAR"&&parts.size()>2)
            caption="InSAR · "+parts[1].left(8)+" / "+parts[2].left(8);
        r.spec={{"caption",caption},{"name","ASF DEM"},{"provider","ASF DAAC"},{"surface","DEM"},{"spacingCode","ASF"},
                {"unit","m"},{"ruleVersion","6.6.2.6"},{"heightEvidence",h.json()}};
        r.assets=h.files;
        if(h.completed)r.passed<<"场景日志和格网读取完成";
        r.passed<<"场景命名"<<"单波段空间栅格";
        if(h.family.isEmpty()||!f.suffix().startsWith("tif",Qt::CaseInsensitive))r.errors<<"需要 ASF DEM TIFF";
        if(h.conflict())r.errors<<h.history();
        if(m.scale!=1||m.offset!=0)r.errors<<"非常规高程比例或偏移";
        if(h.family=="HyP3 InSAR"||h.family=="HyP3 RTC")r.spec.insert("reference",h.family.contains("RTC")?
            "https://hyp3-docs.asf.alaska.edu/guides/rtc_product_guide/":"https://hyp3-docs.asf.alaska.edu/guides/insar_product_guide/");
        return r;
    }
};
}
