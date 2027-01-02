#pragma once
#include "services/grd/RdInverse.h"
#include "services/grd/RdCrop.h"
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
    bool diagnosticCrop=false,confirmedUnits=false;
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
    auto unit=stats["input"].toObject()["unit"].toString().trimmed().toLower();
    auto name=QFileInfo(job.dem).baseName().toUpper();
    bool metreHint=name.contains("GLO30")||name.contains("GLO_30")||name.startsWith("COPERNICUS_DSM")||
        job.profile.source.contains("Copernicus",Qt::CaseInsensitive)||QStringList{"m","meter","metre","meters","metres"}.contains(unit);
    bool feet=unit.contains("foot")||unit.contains("feet")||unit=="ft";
    report["unitReviewRequired"]=(job.profile.metres!=1&&(metreHint||unit.isEmpty()))||(feet&&job.profile.metres==1);
    report["metresPerUnit"]=job.profile.metres;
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
    report["legacyInverse"]=residuals(geometry,false,true);
    report["rangeModel"]="linear GRSR at azimuth time, SRGR-seeded Newton, bounded endpoint hold";
    report["recordInverse"]=residuals(geometry,true);
    auto invCheck=report["inverse"].toObject();
    // The terminal tie row can reproduce the nearest conversion exactly while
    // disagreeing with continuous interpolation. Never switch the warp to discrete
    // records. Quarantine the entire unsound tie interval, even for near-range ROIs.
    const auto stats=report["rangeDiagnostics"].toObject();
    const int previous=stats["previousTieLine0"].toInt(-1);
    bool passed=stats["completeLattice"].toBool()&&report["rangePassed"].toBool()&&invCheck["withinOnePixel"].toBool();
    const bool terminalOnly=!passed&&previous>0&&stats["completeLattice"].toBool()
        &&stats["overLimit"].toInt()>0&&stats["overLimit"]==stats["lastLineOverLimit"]
        &&invCheck["passingStart0"].toInt(-1)>=0&&invCheck["maxLine"].toDouble()<=1
        &&report["maxClosureM"].toDouble()<geometry.spacing&&stats["nearestMaxM"].toDouble()<.01
        &&report["recordInverse"].toObject()["withinOnePixel"].toBool();
    const int start=std::max(invCheck["firstInteriorLine0"].toInt(),invCheck["passingStart0"].toInt());
    const int end=std::min(previous,invCheck["passingEnd0"].toInt());
    report["boundaryPolicy"]=passed?"sceneVerified":terminalOnly?"quarantineBoundaryIntervals":"blocked";
    if(terminalOnly)report["interiorTieSpan"]=QJsonObject{{"firstLine0",start},{"lastLine0",end},
        {"firstLineFailures",invCheck["firstLineFailures"]},{"lastLineFailures",invCheck["lastLineFailures"]}};
    if(terminalOnly)report["quarantine"]=QJsonObject{{"firstLine0",previous+1},{"lastLine0",geometry.height-1},
        {"lineCount",geometry.height-1-previous},{"reason","terminal continuous GRSR residual exceeds spacing"}};
    report["sceneGeometryPassed"]=passed;
    report["geometryScope"]=job.crop.isValid()?"sourceCrop":"scene";
    if(job.crop.isValid()){
        // Include the complete ring of grid nodes enclosing the requested pixel centres.
        int left=-1,right=geometry.width,top=-1,bottom=geometry.height;
        for(auto p:geometry.points){
            if(p.col<=job.crop.left())left=std::max(left,p.col);
            if(p.col>=job.crop.right())right=std::min(right,p.col);
            if(p.line<=job.crop.top())top=std::max(top,p.line);
            if(p.line>=job.crop.bottom())bottom=std::min(bottom,p.line);
        }
        Geometry local=geometry;
        local.points.clear();
        QSet<int> rows,cols;
        QSet<qint64> nodes;
        for(auto p:geometry.points)if(p.col>=left&&p.col<=right&&p.line>=top&&p.line<=bottom){
            local.points.push_back(p);rows.insert(p.line);cols.insert(p.col);
            nodes.insert(qint64(p.line)*geometry.width+p.col);
        }
        require(rows.size()>=2&&cols.size()>=2&&nodes.size()==rows.size()*cols.size()&&
                left>=0&&right<geometry.width&&top>=0&&bottom<geometry.height,"选区定位网不完整");
        auto roi=local.check(),back=residuals(local);
        roi["inverse"]=back;
        bool localPass=roi["rangePassed"].toBool()&&back["withinOnePixel"].toBool();
        roi["passed"]=localPass;
        report["roiGeometry"]=roi;
        // Require the whole enclosing azimuth strip to pass, including near and far range.
        bool isolated=terminalOnly&&top>=start&&bottom<=end&&report["maxClosureM"].toDouble()<geometry.spacing
            &&invCheck["maxLine"].toDouble()<=1&&report["recordInverse"].toObject()["withinOnePixel"].toBool()
            &&report["rangeDiagnostics"].toObject()["nearestMaxM"].toDouble()<.01;
        for(auto p:geometry.points)if(p.line>=top&&p.line<=bottom){
            RadarPoint a;
            if(std::abs(geometry.distance(p.t,p.col*geometry.spacing,true)-p.slant)>=geometry.spacing||
                inverse(geometry,ecef(p.lon,p.lat,p.height),a)!=Result::Valid||std::abs(a.col-p.col)>1)isolated=false;
        }
        report["endIsolated"]=isolated;
        passed=localPass&&(passed||isolated);
    }
    report["geometryPassed"]=passed;
    report["diagnosticEligible"]=!passed&&terminalOnly&&job.crop.isValid()&&job.crop.top()>=start&&job.crop.bottom()<=end;
    if(model)*model=std::move(geometry);
    report["layerType"]=b.data["layerType"];
    report["manifest"]=p.manifest;report["band"]=b.path;report["polarization"]=b.pol;
    report["source"]=job.source;report["annotation"]=expected;
    report["orbitSource"]="SAFE annotation Earth Fixed, cubic Hermite";
    return report;
}
}
