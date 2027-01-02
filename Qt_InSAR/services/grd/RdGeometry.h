#pragma once
#include "services/grd/BackscatterProduct.h"
#include "sensors/Sentinel1/TOPS/TopsGeometry.h"
#include "domain/spatial/UtmFootprint.h"
#include "algorithms/Terrain/TerrainGrid.h"
#include <QDateTime>
#include <algorithm>

namespace grdrd {
using grd::require;
inline QString text(QDomElement e,QString key){return e.firstChildElement(key).text().trimmed();}
inline double number(QString s){
    bool ok=false;double d=s.toDouble(&ok);
    require(ok&&std::isfinite(d),"注释数值无效 "+s.left(40));return d;
}
// Preserve SAFE fractional seconds and handle UTC date rollover.
inline qint64 utc(QString s){
    auto m=QRegularExpression("^(\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2})(?:[.](\\d{1,6}))?Z?$").match(s);
    auto dt=QDateTime::fromString(m.captured(1)+"Z",Qt::ISODate);
    require(m.hasMatch()&&dt.isValid(),"无效 UTC "+s);
    return dt.toSecsSinceEpoch()*1000000LL+m.captured(2).leftJustified(6,'0').toInt();
}
inline grd::Values coefficients(QDomElement e,QString tag){
    auto a=e.firstChildElement(tag);grd::Values v;
    for(auto s:a.text().simplified().split(' '))v.push_back(number(s));
    require(v.size()>=2&&v.size()<=32&&(!a.hasAttribute("count")||a.attribute("count").toInt()==int(v.size())),"多项式阶数异常");
    return v;
}
struct Conversion {
    double t,sr0,gr0;
    grd::Values srgr,grsr;
    double eval(double x,bool toSlant)const{
        const auto& v=toSlant?grsr:srgr;
        x-=toSlant?gr0:sr0;
        double result=0;
        for(auto it=v.rbegin();it!=v.rend();++it)result=result*x+*it;
        require(std::isfinite(result),"距离转换溢出");return result;
    }
};
struct Orbit {double t;tops::State state;};
struct Tie {double lon,lat,t,slant;int col,line;double height;};
template<class T> inline int interval(const std::vector<T>& v,double t){
    require(v.size()>=2&&std::isfinite(t),"时间序列不可用");
    auto i=std::upper_bound(v.begin(),v.end(),t,[](double a,const T& b){return a<b.t;});
    return std::clamp(int(i-v.begin())-1,0,int(v.size())-2);
}
struct Geometry {
    int width=0,height=0;
    qint64 epoch=0;
    double duration=0,spacing=0,dt=0;
    std::vector<Orbit> orbit;
    std::vector<Conversion> conversions;
    std::vector<Tie> points;
    spatial::UtmFootprint extent;
    tops::State state(double t)const{
        int i=interval(orbit,t);
        const auto& a=orbit[i];const auto& b=orbit[i+1];
        require(t>=a.t&&t<=b.t,"轨道不覆盖目标时刻，禁止外推");
        return tops::hermite(a.state,b.state,b.t-a.t,(t-a.t)/(b.t-a.t));
    }
    double distance(double t,double x,bool toSlant)const{
        int i=interval(conversions,t);
        const auto& a=conversions[i];const auto& b=conversions[i+1];
        double gap=b.t-a.t;
        require(t>=a.t-std::min(1.,gap)&&t<=b.t+std::min(1.,gap),"距离转换记录超出端点容限");
        double u=std::clamp((t-a.t)/gap,0.,1.);
        return (1-u)*a.eval(x,toSlant)+u*b.eval(x,toSlant);
    }
    // Invert the time-interpolated GRSR. SRGR provides only the initial guess.
    double ground(double t,double slant)const{
        double x=distance(t,slant,false);
        int i=interval(conversions,t);
        const auto &a=conversions[i],&b=conversions[i+1];
        double u=std::clamp((t-a.t)/(b.t-a.t),0.,1.);
        for(int k=0;k<4;++k){
            auto value=[&](const Conversion& c,double& derivative){
                double v=0;derivative=0;
                for(auto it=c.grsr.rbegin();it!=c.grsr.rend();++it){
                    derivative=derivative*(x-c.gr0)+v;
                    v=v*(x-c.gr0)+*it;
                }
                return v;
            };
            double da,db;
            double diff=(1-u)*value(a,da)+u*value(b,db)-slant;
            double slope=(1-u)*da+u*db;
            require(slope>1e-6&&std::isfinite(diff),"距离反解导数异常");
            if(std::abs(diff)<1e-6)return x;
            x-=diff/slope;
        }
        require(std::abs(distance(t,x,true)-slant)<1e-5,"距离反解未收敛");
        return x;
    }
    static Geometry read(QString path,QString pol,int w,int h){
        auto root=grd::xml(path),head=root.firstChildElement("adsHeader");
        require(root.tagName()=="product"&&text(head,"productType")=="GRD"&&text(head,"polarisation")==pol,"GRD 类型或极化不符");
        auto info=root.firstChildElement("imageAnnotation").firstChildElement("imageInformation");
        Geometry g;g.width=w;g.height=h;
        require(w>1&&h>1&&grd::integer(info,"numberOfSamples")==w&&grd::integer(info,"numberOfLines")==h,"注释与产品尺寸不同");
        g.epoch=utc(text(info,"productFirstLineUtcTime"));
        auto seconds=[&](QString s){return (utc(s)-g.epoch)*1e-6;};
        g.duration=seconds(text(info,"productLastLineUtcTime"));
        g.spacing=number(text(info,"rangePixelSpacing"));g.dt=number(text(info,"azimuthTimeInterval"));
        require(g.spacing>0&&g.dt>0&&g.duration>0&&std::abs(g.duration-(h-1)*g.dt)<g.dt,"方位时间或地距采样不一致");
        auto list=[&](QString tag,QString entry){
            auto e=root.elementsByTagName(tag).at(0).toElement();
            auto nodes=e.elementsByTagName(entry);
            require(nodes.count()>=2&&nodes.count()==e.attribute("count").toInt(),"列表数量异常 "+tag);return nodes;
        };
        auto os=list("orbitList","orbit");
        for(int i=0;i<os.count();++i){
            auto e=os.at(i).toElement();
            auto vec=[&](QString key){
                auto v=e.firstChildElement(key);
                return tops::Vec{number(text(v,"x")),number(text(v,"y")),number(text(v,"z"))};
            };
            Orbit o{seconds(text(e,"time")),{vec("position"),vec("velocity")}};
            require(text(e,"frame")=="Earth Fixed"&&o.state.pos.norm()>6.5e6&&o.state.pos.norm()<8e6&&
                o.state.vel.norm()>6000&&o.state.vel.norm()<9000&&(!i||(o.t>g.orbit.back().t&&o.t-g.orbit.back().t<=30)),"ECEF 轨道单位、历元或间隔异常");
            g.orbit.push_back(o);
        }
        g.state(0);g.state(g.duration);
        auto cs=list("coordinateConversionList","coordinateConversion");
        for(int i=0;i<cs.count();++i){
            auto e=cs.at(i).toElement();
            Conversion c{seconds(text(e,"azimuthTime")),number(text(e,"sr0")),number(text(e,"gr0")),
                coefficients(e,"srgrCoefficients"),coefficients(e,"grsrCoefficients")};
            require(!i||(c.t>g.conversions.back().t&&c.t-g.conversions.back().t<=2),"距离转换历元重复、逆序或间隔过大");
            g.conversions.push_back(c);
        }
        auto pts=list("geolocationGridPointList","geolocationGridPoint");
        QSet<int> corners;
        for(int i=0;i<pts.count();++i){
            auto e=pts.at(i).toElement();
            Tie p{number(text(e,"longitude")),number(text(e,"latitude")),seconds(text(e,"azimuthTime")),
                number(text(e,"slantRangeTime"))*149896229.,grd::integer(e,"pixel"),grd::integer(e,"line"),number(text(e,"height"))};
            require(p.col>=0&&p.line>=0&&p.col<w&&p.line<h&&std::abs(p.t-p.line*g.dt)<2*g.dt&&p.slant>0,"定位点行列、斜距或时刻异常");
            if((!p.col||p.col==w-1)&&(!p.line||p.line==h-1))corners.insert((p.col?1:0)+(p.line?2:0));
            g.extent.add(p.lon,p.lat);g.points.push_back(p);
        }
        require(corners.size()==4,"定位网缺少影像角点");
        return g;
    }
    const Conversion& nearestRecord(double t)const{
        int i=interval(conversions,t);
        return conversions[i+(t-conversions[i].t>conversions[i+1].t-t)];
    }
    QJsonObject check()const{
        auto mid=state(duration*.5);
        double closure=0,err=0,sum=0,sq=0,nearMax=0;
        std::vector<double> errors;
        QJsonArray details;
        QJsonObject worst;
        int over=0,tailOver=0;double interiorMax=0;
        int previous=-1;
        QSet<int> rows,cols;
        QSet<qint64> nodes;
        for(auto p:points){
            rows.insert(p.line);cols.insert(p.col);
            nodes.insert(qint64(p.line)*width+p.col);
            if(p.line<height-1)previous=std::max(previous,p.line);
            double x=p.col*spacing;
            double s=distance(p.t,x,true);
            auto& rec=nearestRecord(p.t);
            double delta=s-p.slant,absErr=std::abs(delta),nr=rec.eval(x,true)-p.slant;
            nearMax=std::max(nearMax,std::abs(nr));
            errors.push_back(absErr);sum+=delta;sq+=delta*delta;
            if(absErr>=spacing){++over;if(p.line==height-1)++tailOver;}
            if(p.line!=height-1)interiorMax=std::max(interiorMax,absErr);
            const int idx=interval(conversions,p.t);
            const double t0=conversions[idx].t,t1=conversions[idx+1].t;
            QJsonObject item{{"line0",p.line},{"pixel0",p.col},{"longitude",p.lon},{"latitude",p.lat},
                {"leftS",t0},{"rightS",t1},{"rightWeight",std::clamp((p.t-t0)/(t1-t0),0.,1.)},{"timeS",p.t},{"nearestRecordS",rec.t},{"linearMinusXmlM",delta},{"nearestMinusXmlM",nr}};
            details.append(item);
            if(worst.isEmpty()||absErr>err){worst=item;err=absErr;}
            closure=std::max(closure,std::abs(distance(p.t,s,false)-x));
        }
        for(double t:{0.,duration*.5,duration}){
            double prev=0;
            for(int k=0;k<=64;++k){
                double s=distance(t,(width-1)*spacing*k/64,true);
                require(s>prev,"地距至斜距非单调");prev=s;
            }
        }
        require(!errors.empty(),"缺少距离核查点");
        std::sort(errors.begin(),errors.end());
        auto pct=[&](double q){return errors[size_t(std::ceil(q*errors.size()))-1];};
        QJsonObject stats{{"signedMeanM",sum/errors.size()},{"rmseM",std::sqrt(sq/errors.size())},
            {"p95AbsM",pct(.95)},{"p99AbsM",pct(.99)},{"overLimit",over},{"worst",worst},
            {"previousTieLine0",previous},
            {"completeLattice",rows.size()>=2&&cols.size()>=2&&size_t(nodes.size())==points.size()&&
                qint64(rows.size())*cols.size()==nodes.size()},
            {"lastLineOverLimit",tailOver},{"nonLastLineMaxM",interiorMax},{"nearestMaxM",nearMax},{"points",details}};
        return {{"rangeDiagnostics",stats},{"rangePassed",closure<spacing&&err<spacing},{"orbitCount",int(orbit.size())},{"conversionCount",int(conversions.size())},{"tiePoints",int(points.size())},
            {"firstUtcUs",QString::number(epoch)},{"durationS",duration},{"lineIntervalS",dt},{"groundSpacingM",spacing},
            {"midPositionECEFm",QJsonArray{mid.pos.x,mid.pos.y,mid.pos.z}},{"midVelocityMps",QJsonArray{mid.vel.x,mid.vel.y,mid.vel.z}},
            {"startHoldS",std::max(0.,conversions.front().t)},{"endHoldS",std::max(0.,duration-conversions.back().t)},
            {"maxClosureM",closure},{"maxAnnotationSlantResidualM",err}};
    }
};
}
