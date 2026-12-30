#pragma once
#include "RdInverse.h"
#include "RdCrop.h"
namespace grdrd {
// Each zone gets a conservative rectangle. Pixels outside the zone and actual
// radar footprint must be masked by the future inverse mapping stage.
inline QJsonArray grids(const spatial::UtmFootprint& f,double step){
    require(f.count&&f.west<f.east&&f.south<f.north&&step>=1&&step<=1000,"无效格网范围或像元间距");
    QJsonArray result;
    for(int zone=1;zone<=60;++zone){
        double left=std::max(f.west,6.*zone-186),right=std::min(f.east,6.*zone-180);
        if(left>=right)continue;
        spatial::UtmFootprint part;part.add(left,f.south);part.add(right,f.north);
        int code=part.select();
        OGRSpatialReference geo,target;
        require(geo.importFromEPSG(4326)==OGRERR_NONE&&target.importFromEPSG(code)==OGRERR_NONE,"无法加载目标 EPSG");
        spatial::CoordinateService transform(geo,target);
        require(transform.ready(),transform.error());
        double xmin=1e20,ymin=1e20,xmax=-1e20,ymax=-1e20;
        auto add=[&](double x,double y){
            auto v=transform.convert({x,y});require(v.ok(),v.detail);
            xmin=std::min(xmin,v.point.x);xmax=std::max(xmax,v.point.x);
            ymin=std::min(ymin,v.point.y);ymax=std::max(ymax,v.point.y);
        };
        for(int k=0;k<=256;++k){
            double x=left+(right-left)*k/256.,y=f.south+(f.north-f.south)*k/256.;
            add(x,f.south);add(x,f.north);add(left,y);add(right,y);
        }
        add(std::clamp(6.*zone-183,left,right),f.south);
        add(std::clamp(6.*zone-183,left,right),f.north);
        double x0=std::floor(xmin/step)-1,y0=std::ceil(ymax/step)+1;
        auto obj=part.report(code);obj["policy"]="split-UTM-envelope";
        obj["width"]=int(std::ceil(xmax/step)+1-x0);obj["height"]=int(y0-std::floor(ymin/step)+1);
        obj["geoTransform"]=QJsonArray{x0*step,step,0,y0*step,0,-step};
        obj["pixelConvention"]="area; centre at +0.5,+0.5";result.append(obj);
    }
    require(!result.isEmpty(),"无法分带");return result;
}
struct Request {
    QString manifest,bandPath,source,dem;
    TerrainProfile profile;
    double step=10;
    QRect crop;
    bool diagnosticCrop=false;
};
inline QJsonObject inspect(const Geometry& g,const Request& job){
    QJsonObject report=g.check();
    report["stage"]="preflight";report["terrainCorrected"]=false;
    report["version"]=INSAR_VERSION;report["pixelSizeM"]=job.step;
    std::vector<spatial::XY> samples;
    if(job.crop==QRect()){
        report["grids"]=grids(g.extent,job.step);
        for(auto p:g.points)samples.push_back({p.lon,p.lat});
    }else{
        auto c=cropPlan(g,job.crop);
        samples=std::move(c.samples);
        report["grids"]=grids(c.extent,job.step);
        report["sourceCrop"]=QJsonObject{{"column0",job.crop.x()},{"line0",job.crop.y()},
            {"width",job.crop.width()},{"height",job.crop.height()},{"bufferM",3000}};
    }
    report["demSampleCount"]=int(samples.size());
    report["dem"]=job.dem;report["demStatus"]="notProvided";
    if(job.dem.isEmpty())return report;
    OGRSpatialReference geo;
    require(geo.importFromEPSG(4326)==OGRERR_NONE,"无法建立 WGS84");
    geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    TerrainGrid dem;
    if(!dem.open(job.dem,job.profile,&geo)){
        report["demStatus"]="blocked";
        report["issue"]=dem.issue.isEmpty()?QString("请在 DEM/DSM 中核验基准、单位和改正格网并设为处理地形"):dem.issue;
        return report;
    }
    int good=0;double lo=1e10,hi=-1e10;
    for(auto point:samples){
        double h=0;
        if(!dem.mapHeight(point.x,point.y,h))continue;
        ++good;lo=std::min(lo,h);hi=std::max(hi,h);
    }
    auto stats=dem.report();
    report["terrain"]=stats;report["demHits"]=good;
    report["demStatus"]=stats["ioError"].toBool()?"readError":!good?"noOverlapAtSamples":
        good==int(samples.size())?"allSamplesValid":"partial";
    if(good){report["minEllipsoidM"]=lo;report["maxEllipsoidM"]=hi;}
    return report;
}
inline QJsonObject plan(const Request& job,Geometry* model=nullptr){
    auto p=backscatter::Product::read(job.manifest);
    require(!p.metadata["terrainCorrected"].toBool(),"仅接受未地形校正的 GRD");
    backscatter::Band b;
    for(auto x:p.bands)if(!x.mask&&x.path==job.bandPath)b=x;
    require(!b.path.isEmpty(),"请选择后向散射功率波段");
    QString expected;
    for(auto v:p.metadata["reports"].toArray()){
        auto r=v.toObject();
        if(r["polarization"]==b.pol){
            require(expected.isEmpty(),"重复的源极化记录");expected=r["annotation"].toString();
        }
    }
    require(QRegularExpression("^s1[a-z0-9]+-[a-z0-9]+-grd-[a-z0-9-]+[.]xml$").match(expected).hasMatch(),"缺少可信的源注释名称");
    auto inv=s1meta::Inventory::read(job.source);
    require(inv.error.isEmpty(),inv.error);
    bool found=false;
    for(auto v:inv.bands){
        auto row=v.toObject();
        if(row["file"]==expected&&row["type"]=="GRD"&&row["key"].toString().section('/',1,1)==b.pol)found=true;
    }
    require(found,"源 SAFE 与当前成果的注释名或极化不一致");
    auto geometry=Geometry::read(inv.safeRoot+"/annotation/"+expected,b.pol,b.data["width"].toInt(),b.data["height"].toInt());
    auto report=inspect(geometry,job);
    report["inverse"]=residuals(geometry);
    auto invCheck=report["inverse"].toObject();
    bool passed=report["rangePassed"].toBool()&&invCheck["withinOnePixel"].toBool();
    report["geometryPassed"]=passed;
    report["diagnosticEligible"]=false;
    if(!passed){
        auto reference=residuals(geometry,true);
        report["recordInverse"]=reference;
        const auto stats=report["rangeDiagnostics"].toObject();
        const auto last=geometry.height-1;
        bool endOnly=stats["overLimit"].toInt()>0 && job.crop.isValid()
            && job.crop.bottom()<last-1 && invCheck["maxLine"].toDouble()<=1;
        int previous=-1;
        for(auto point:geometry.points){
            if(point.line<last)previous=std::max(previous,point.line);
        }
        for(auto item:stats["points"].toArray()){
            auto row=item.toObject();
            if(row["line0"].toInt()!=last&&std::abs(row["linearMinusXmlM"].toDouble())>=geometry.spacing)endOnly=false;
        }
        report["diagnosticEligible"]=endOnly&&job.crop.bottom()<=previous
            &&report["maxClosureM"].toDouble()<geometry.spacing&&stats["nearestMaxM"].toDouble()<0.01
            &&reference["withinOnePixel"].toBool();
    }
    if(model)*model=std::move(geometry);
    report["manifest"]=p.manifest;report["band"]=b.path;report["polarization"]=b.pol;
    report["source"]=job.source;report["annotation"]=expected;
    report["orbitSource"]="SAFE annotation Earth Fixed, cubic Hermite";
    return report;
}
}
