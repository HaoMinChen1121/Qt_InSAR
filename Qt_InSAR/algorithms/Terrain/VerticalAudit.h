#pragma once
#include "algorithms/Terrain/TerrainGrid.h"
#include "core/Utilities/Version.h"
#include <QDateTime>
#include <QDir>
#include <atomic>

namespace terrain {
class VerticalAudit {
    using Transform=std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>;
    Transform reference{nullptr,OCTDestroyCoordinateTransformation};
    TerrainGrid terrain;
    OGRSpatialReference geo;
    QString path;
    bool checkReference=false;
    static constexpr double closureTolerance=1e-6,referenceTolerance=.001;
public:
    QString issue;
    // Independent PROJ interpolation on the same validated grid. No automatic grid substitution.
    static OGRCoordinateTransformation* pipeline(QString file){
        file=QDir::fromNativeSeparators(QFileInfo(file).absoluteFilePath());
        if(file.contains('"')||file.contains(','))return nullptr;
        auto op=QStringLiteral("+proj=pipeline +step +proj=unitconvert +xy_in=deg +xy_out=rad +step +proj=vgridshift +grids=\"%1\" +multiplier=1").arg(file);
        OGRCoordinateTransformationOptions opt;
        if(!opt.SetCoordinateOperation(op.toUtf8(),false))return nullptr;
        return OGRCreateCoordinateTransformation(nullptr,nullptr,opt);
    }
    bool open(const QString& file,const TerrainProfile& p){
        issue.clear();path.clear();reference.reset();checkReference=false;
        if(geo.importFromEPSG(4326)!=OGRERR_NONE){issue="无法加载 WGS 84";return false;}
        geo.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if(!terrain.open(file,p,&geo)){
            issue=terrain.issue;
            if(issue.isEmpty())issue=terrain.needsReview?"自定义格网尚未核验，请重新确认高程设置":
                terrain.coverage()["status"]=="disjoint"?terrain.preview():"请检查高程配置、格网文件、来源声明和覆盖范围";
            return false;
        }
        path=QFileInfo(file).absoluteFilePath();
        checkReference=terrain.gridIdentity()["evidence"].toString().startsWith("reference");
        if(checkReference)reference.reset(pipeline(p.grid));
        return true;
    }
    QJsonObject point(double lon,double lat)const{
        if(path.isEmpty()||!(lon>=-180&&lon<=180&&lat>=-90&&lat<=90))return {{"status","invalidCoordinate"}};
        auto v=terrain.inspectMapPoint(lon,lat);
        v["longitude"]=lon;v["latitude"]=lat;
        if(v["status"]!="ok")return v;
        if(v["closureM"].toDouble()>closureTolerance)v["status"]="closureExceeded";
        if(checkReference){
            double z=v["sourceM"].toDouble();int ok=0;
            if(!reference||!reference->Transform(1,&lon,&lat,&z,&ok)||!ok||!std::isfinite(z)){
                v["status"]="referenceUnavailable";return v;
            }
            v["projHeightM"]=z;
            const auto diff=std::abs(z-v["ellipsoidM"].toDouble());
            v["projDifferenceM"]=diff;
            if(diff>referenceTolerance)v["status"]="referenceExceeded";
        }
        return v;
    }
    QJsonObject report()const{
        return {{"version",INSAR_VERSION},{"timestampUTC",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"file",path},{"pointCRS","EPSG:4326"},{"gdalVersion",QString::fromUtf8(GDALVersionInfo("RELEASE_NAME"))},{"interpolation","bilinear"},
            {"reference",checkReference?"PROJ vgridshift":"notApplicable"},
            {"maxClosureM",closureTolerance},{"maxProjDifferenceM",referenceTolerance},{"terrain",terrain.report()}};
    }
    QJsonObject audit(const std::atomic_bool& stop)const{
        Raster src;
        if(path.isEmpty()||!src.open(path))return {{"error","无法读取地形文件"}};
        OGRCoordinateTransformationOptions opt;opt.SetBallparkAllowed(false);opt.SetOnlyBest(true);
        Transform tr(OGRCreateCoordinateTransformation(&src.horizontal(),&geo,opt),OCTDestroyCoordinateTransformation);
        if(!tr)return {{"error","水平坐标转换不可用"}};
        auto& m=src.m;const auto g=m.gt;
        int nx=std::min(25,m.w),ny=std::min(25,m.h),valid=0,passed=0,compared=0;
        double closure=0,diff=0;
        QJsonObject counts;QJsonArray rows;
        for(int j=0;j<ny;++j)for(int i=0;i<nx;++i){
            if(stop.load())return {{"error","已取消"}};
            int c=int(std::round(double(m.w-1)*i/(nx-1))),r=int(std::round(double(m.h-1)*j/(ny-1)));
            double x=g[0]+(c+.5)*g[1]+(r+.5)*g[2],y=g[3]+(c+.5)*g[4]+(r+.5)*g[5],z=0;int ok=0;
            auto v=tr->Transform(1,&x,&y,&z,&ok)&&ok?point(x,y):QJsonObject{{"status","transformFailed"}};
            v["column1"]=c+1;v["row1"]=r+1;
            auto status=v["status"].toString();counts[status]=counts.value(status).toInt()+1;
            if(status=="ok")++passed;
            if(v.contains("ellipsoidM")){++valid;closure=std::max(closure,v["closureM"].toDouble());}
            if(v.contains("projDifferenceM")){++compared;diff=std::max(diff,v["projDifferenceM"].toDouble());}
            rows.append(v);
        }
        auto o=report();
        o["scope"]=m.w==nx&&m.h==ny?"allPixelCentres":"sampledPixelCentres";
        o["samples"]=rows.size();o["valid"]=valid;o["passed"]=passed;o["compared"]=compared;
        o["validPercent"]=100.*valid/rows.size();o["counts"]=counts;o["points"]=rows;
        if(valid)o["observedMaxClosureM"]=closure;
        if(compared)o["observedMaxProjDifferenceM"]=diff;
        o["result"]=!valid?"noValidSamples":passed<valid||terrain.failed()?"review":valid<rows.size()?"partial":"passed";
        return o;
    }
};
}
