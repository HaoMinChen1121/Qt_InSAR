#pragma once
#include "domain/spatial/ReferenceModel.h"
#include <memory>
#include <vector>
#include <limits>

namespace spatial {
enum class Failure { Ok, Reference, Input, Operation, Transform, Outside, UnknownArea, Fallback };
struct XY {
    double x=std::numeric_limits<double>::quiet_NaN(),y=x;
    bool finite()const{return std::isfinite(x)&&std::isfinite(y);}
};
struct Result {
    XY point;
    Failure status=Failure::Ok;
    QString detail;
    bool ok()const{return status==Failure::Ok && point.finite();}
    static Result fail(Failure f,QString why){return {XY{},f,why};}
};
inline bool inside(XY ll,double w,double s,double e,double n){
    constexpr double eps=1e-9;
    return ll.finite() && ll.y>=s-eps && ll.y<=n+eps &&
        (w<=e ? ll.x>=w-eps && ll.x<=e+eps : ll.x>=w-eps || ll.x<=e+eps);
}
inline bool validDegrees(XY ll){return inside(ll,-180,-90,180,90);}
inline bool inArea(const ReferenceModel& r,XY ll){
    return r.hasArea && inside(ll,r.west,r.south,r.east,r.north);
}

// One instance per worker. Strict 2D operations only, native units, GIS axis order.
class CoordinateService {
    using Op=std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>;
    Op geographic{nullptr,OCTDestroyCoordinateTransformation},target{nullptr,OCTDestroyCoordinateTransformation};
    ReferenceModel src,dst;
    Result setup=Result::fail(Failure::Reference,"无效或不支持的二维空间参考");
    // WKT1 frequently omits USAGE. Confirm semantic equivalence before borrowing bounds.
    static void restoreArea(OGRSpatialReference& s,ReferenceModel& model){
        if(model.hasArea||!model.authority.startsWith("EPSG:"))return;
        OGRSpatialReference canonical;
        const int code=model.authority.mid(5).toInt();
        if(code<=0||canonical.importFromEPSG(code)!=OGRERR_NONE)return;
        canonical.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        if(s.IsSame(&canonical))
            model.hasArea=canonical.GetAreaOfUse(&model.west,&model.south,&model.east,&model.north,nullptr);
    }
    static Result apply(Op& op,XY p){
        int success=0;
        if(!op->Transform(1,&p.x,&p.y,nullptr,&success)||!success||!p.finite())
            return Result::fail(Failure::Transform,"坐标转换失败或结果非有限");
        return {p,Failure::Ok,{}};
    }
public:
    CoordinateService(OGRSpatialReference a,OGRSpatialReference b){
        src=ReferenceModel::describe(&a,Role::Calculation,Origin::Task);
        dst=ReferenceModel::describe(&b,Role::Calculation,Origin::Task);
        if(!src.horizontal()||!dst.horizontal()||src.dimensions!=2||dst.dimensions!=2||
           src.declaration.epoch!=0||dst.declaration.epoch!=0)return;
        a.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        b.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        restoreArea(a,src);restoreArea(b,dst);
        if(!src.hasArea||!dst.hasArea){
            setup=Result::fail(Failure::UnknownArea,"计算参考缺少适用范围");return;
        }
        setup=Result::fail(Failure::Operation,"无法建立严格转换，请核查 PROJ 数据库与格网");
        OGRSpatialReference ll;
        if(ll.importFromEPSG(4326)!=OGRERR_NONE)return;
        ll.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        OGRCoordinateTransformationOptions options;
        if(!options.SetBallparkAllowed(false)||!options.SetOnlyBest(true))return;
        geographic.reset(OGRCreateCoordinateTransformation(&a,&ll,options));
        target.reset(OGRCreateCoordinateTransformation(&a,&b,options));
        if(geographic&&target)setup={};
    }
    bool ready()const{return setup.status==Failure::Ok;}
    QString error()const{return setup.detail;}
    // One projected scanline to EPSG:4326. Same area checks as convert().
    bool geographicRow(double* x,double* y,int n,int* ok){
        if(!ready()||src.kind==Kind::Geographic||dst.authority!="EPSG:4326"||n<=0)return false;
        if(!geographic->Transform(n,x,y,nullptr,ok))return false;
        for(int i=0;i<n;++i){
            XY p{x[i],y[i]};
            if(!ok[i]||!p.finite())return false;
            ok[i]=validDegrees(p)&&inArea(src,p)&&inArea(dst,p);
        }
        return true;
    }
    Result convert(XY p){
        if(!ready())return setup;
        if(!p.finite())return Result::fail(Failure::Input,"非有限输入坐标");
        if(src.kind==Kind::Geographic){
            const double degree=src.unitToSI*57.29577951308232;
            if(!validDegrees({p.x*degree,p.y*degree}))return Result::fail(Failure::Input,"经纬度超限");
        }
        auto ll=apply(geographic,p);
        if(!ll.ok())return ll;
        if(!validDegrees(ll.point)||!inArea(src,ll.point)||!inArea(dst,ll.point))
            return Result::fail(Failure::Outside,"超出源或目标 CRS 适用范围");
        return apply(target,p);
    }
    std::vector<Result> batch(const std::vector<XY>& points){
        std::vector<Result> out;out.reserve(points.size());
        for(auto p:points)out.push_back(convert(p));
        return out;
    }
};
}
