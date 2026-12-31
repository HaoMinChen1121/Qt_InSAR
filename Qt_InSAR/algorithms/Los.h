#pragma once
#include "domain/spatial/InheritedGrid.h"
#include <gdal_priv.h>
#include <QRect>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include <functional>
#include <limits>

namespace los {
using stage::ensure;
using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
using V=std::vector<double>;
constexpr double pi=3.141592653589793;
struct Options {
    QString input,output,asfPhase,asfLos;
    QJsonObject obs;
    QRect roi;
    int grade=2;
    double limit=0;
};
inline QJsonObject observation(QString path){
    for(int i=0;i<9&&!path.isEmpty();++i){
        auto d=stage::read(path);
        if(d["observation"].isObject())return d["observation"].toObject();
        auto base=QFileInfo(path).dir();
        if(d["productType"]=="Interferogram"){
            auto m=d["metadata"].toObject();
            auto r=m["pair"].toObject();
            r["wavelengthM"]=m["processing"].toObject()["interferogram"].toObject()["wavelength"];
            r["origin"]="legacy IFG - confirm";
            return r;
        }
        path=provenance::resolve(base,d,"source");
        if(path.endsWith(".tif",Qt::CaseInsensitive))path=QFileInfo(path).dir().filePath("unwrapped.qsar");
    }
    return {};
}
inline double factor(const QJsonObject& o){
    auto time=[](QString t){
        auto d=QDateTime::fromString(t,Qt::ISODate);
        if(d.timeSpec()==Qt::LocalTime)d.setTimeSpec(Qt::UTC);
        return d;
    };
    auto m=time(o["masterTime"].toString()),s=time(o["slaveTime"].toString());
    double w=o["wavelengthM"].toDouble();
    ensure(m.isValid()&&s.isValid()&&m!=s&&w>0&&w<2,"Check acquisition times and wavelength (m)");
    double hz=o["frequencyHz"].toDouble();
    if(o.contains("frequencyHz"))ensure(hz>0&&std::abs(w*hz/299792458.-1)<1e-5,"Wavelength and frequency disagree");
    ensure(o["order"]=="master*conj(slave)"&&o["flatEarthRemoved"].toBool()&&o["topographicPhaseRemoved"].toBool(),"Require differential phase and known convention");
    return (m<s?-1.:1.)*1000*w/(4*pi);
}
inline double quantile(V& a,double f){
    ensure(!a.empty(),"No valid samples");
    auto k=size_t(f*(a.size()-1));std::nth_element(a.begin(),a.begin()+k,a.end());
    if(f==.5&&a.size()%2==0)return (a[k]+*std::min_element(a.begin()+k+1,a.end()))*.5;
    return a[k];
}
struct Raster {
    DS ds{nullptr,GDALClose};
    V line;double gt[6],nd=0;int w,h,has=0;
    Raster(QString path,Raster* like=nullptr){
        ds.reset(static_cast<GDALDataset*>(GDALOpen(path.toUtf8(),GA_ReadOnly)));
        ensure(ds&&ds->GetRasterCount()==1&&ds->GetSpatialRef()&&ds->GetGeoTransform(gt)==CE_None,path+" requires georeferencing");
        w=ds->GetRasterXSize();h=ds->GetRasterYSize();line.resize(w);
        nd=ds->GetRasterBand(1)->GetNoDataValue(&has);
        if(like){
            ensure(w==like->w&&h==like->h&&ds->GetSpatialRef()->IsSame(like->ds->GetSpatialRef()),"Grid mismatch: "+path);
            spatial::PixelGrid other;
            ensure(other.init(like->gt,w,h)&&other.aligned(gt),"Pixel origin/spacing mismatch: "+path);
            auto point=[](GDALDataset* p){return QString::fromUtf8(p->GetMetadataItem("AREA_OR_POINT"))=="Point";};
            ensure(point(ds.get())==point(like->ds.get()),"Pixel registration mismatch: "+path);
        }
    }
    void read(int y){
        auto b=ds->GetRasterBand(1);
        ensure(b->RasterIO(GF_Read,0,y,w,1,line.data(),w,1,GDT_Float64,0,0)==CE_None,"Read failed");
        if(has)for(auto& v:line)if(v==nd)v=NAN;
        if(!(b->GetMaskFlags()&(GMF_ALL_VALID|GMF_NODATA))){
            std::vector<unsigned char> ok(w);
            ensure(b->GetMaskBand()->RasterIO(GF_Read,0,y,w,1,ok.data(),w,1,GDT_Byte,0,0)==CE_None,"Mask read failed");
            for(int x=0;x<w;x++)if(!ok[x])line[x]=NAN;
        }
    }
    double operator[](int i)const{return line[i];}
};
inline QString band(QString path,QString suffix){
    for(auto v:stage::read(path)["bands"].toArray()){
        auto file=v.toObject()["file"].toString();
        if(file.endsWith("_"+suffix+"_geo.tif"))return QFileInfo(path).dir().absoluteFilePath(file);
    }
    return {};
}
// Online centered covariance for z = a + b E + c N. Diagnostic only.
struct Plane {
    double n=0,x=0,y=0,z=0,xx=0,xy=0,yy=0,xz=0,yz=0,zz=0;
    void add(double e,double north,double v){
        double dx=e-x,dy=north-y,dz=v-z;
        ++n;x+=dx/n;y+=dy/n;z+=dz/n;
        xx+=dx*(e-x);xy+=dx*(north-y);yy+=dy*(north-y);
        xz+=dx*(v-z);yz+=dy*(v-z);zz+=dz*(v-z);
    }
    QJsonObject report()const{
        double det=xx*yy-xy*xy;
        if(n<4||det<=1e-12*xx*yy)return {};
        double b=(yy*xz-xy*yz)/det,c=(xx*yz-xy*xz)/det;
        double residual=std::max(0.,zz-b*xz-c*yz);
        QJsonObject r{{"pixels",n},{"eastMmKm",b},{"northMmKm",c},{"residualRmsMm",std::sqrt(residual/n)},
          {"centerEastKm",x},{"centerNorthKm",y},{"centerMm",z}};
        if(zz>0)r["rSquared"]=1-residual/zz;
        return r;
    }
};
struct Stats {
    double n=0,sum=0,sq=0,absSum=0,peak=0;
    void add(double x){++n;sum+=x;sq+=x*x;absSum+=std::abs(x);peak=std::max(peak,std::abs(x));}
    QJsonObject json()const{
        if(!n)return {};
        return {{"pixels",n},{"meanMm",sum/n},{"maeMm",absSum/n},{"rmsMm",std::sqrt(sq/n)},{"maxAbsMm",peak}};
    }
};
inline QString run(const Options& o,std::function<bool(int)> progress=[](int){return true;}){
    const double k=factor(o.obs);
    auto root=stage::read(o.input);
    ensure(root["productType"]=="GeocodedPhase"&&!root["radar"].toBool(),"Select geocoded.qsar");
    ensure(root["coordinateDomain"]!="radar"&&root["unit"].toString("rad")=="rad","Expected map phase in radians");
    auto file=band(o.input,"unw_phase");
    auto pol=QFileInfo(file).fileName().section('_',1,1);
    ensure(pol=="VV"||pol=="VH"||pol=="HH"||pol=="HV","Missing S1 map phase");
    Raster phase(file),mask(band(o.input,"mask"),&phase),grade(band(o.input,"reliability"),&phase);
    auto target=spatial::inheritedGrid(phase.ds.get(),root["outputGrid"].toObject());
    auto ccPath=band(o.input,"conncomp");
    Raster cc(ccPath.isEmpty()?band(o.input,"components"):ccPath,&phase);
    auto unit=QString::fromUtf8(phase.ds->GetRasterBand(1)->GetUnitType());
    ensure(unit.isEmpty()||unit=="rad","Phase must be radians");
    const int w=phase.w,h=phase.h;
    ensure(o.roi.isValid()&&QRect(0,0,w,h).contains(o.roi)&&o.grade>=2&&o.grade<=5,"Invalid reference or quality");
    std::unique_ptr<Raster> ap,ad;
    if(!o.asfLos.isEmpty()||!o.asfPhase.isEmpty()){
        ap.reset(new Raster(o.asfPhase,&phase));ad.reset(new Raster(o.asfLos,&phase));
    }
    auto read=[&](int y){
        phase.read(y);mask.read(y);grade.read(y);cc.read(y);
        if(ap){ap->read(y);ad->read(y);}
    };
    auto why=[&](int x){
        if(!std::isfinite(phase[x])||phase[x]==-9999||mask[x]!=1)return 1;
        if(!(grade[x]>=o.grade&&grade[x]<=5))return 2;
        return cc[x]>0&&std::isfinite(cc[x])?0:3;
    };
    V refs,asfRefs,commonRefs;
    double id=0;
    for(int y=o.roi.top();y<=o.roi.bottom();++y){
        ensure(progress(0),"Cancelled");read(y);
        for(int x=o.roi.left();x<=o.roi.right();++x)if(!why(x)){
            if(!id)id=cc[x];
            ensure(id==cc[x],"ROI crosses components. Select a smaller region.");
            refs.push_back(phase[x]);
            if(ap&&std::isfinite((*ad)[x])&&std::isfinite((*ap)[x])){
                asfRefs.push_back(1000*(*ad)[x]);commonRefs.push_back(phase[x]);
            }
        }
    }
    double ref=quantile(refs,.5),ar=ap?quantile(asfRefs,.5):0,cr=ap?quantile(commonRefs,.5):0;
    ensure(QDir().mkpath(o.output),"Invalid output directory");
    QTemporaryDir dir(QDir(o.output).filePath("S1_LOS_XXXXXX"));ensure(dir.isValid(),"Cannot create output");
    QJsonArray bands;std::vector<DS> out;
    auto create=[&](QString tag,QString type,bool real=false){
        auto name="S1_"+pol+"_los_"+tag+".tif";
        DS ds(GetGDALDriverManager()->GetDriverByName("GTiff")->Create(dir.filePath(name).toUtf8(),w,h,1,real?GDT_Float32:GDT_Byte,nullptr),GDALClose);
        ensure(ds&&ds->SetGeoTransform(phase.gt)==CE_None&&ds->SetSpatialRef(phase.ds->GetSpatialRef())==CE_None,"Cannot create "+name);
        if(target["pixelRegistration"]=="Point")
            ensure(ds->SetMetadataItem("AREA_OR_POINT","Point")==CE_None,"无法写入位移像元约定");
        auto b=ds->GetRasterBand(1);
        if(type=="displacement")ds->SetMetadataItem("LOS_POSITIVE","toward_satellite");
        if(real){b->SetNoDataValue(NAN);b->SetUnitType("mm");}
        else b->SetNoDataValue(0);
        bands.append(stage::band(name,pol,type,w,h,out.empty()));out.push_back(std::move(ds));
    };
    create("disp_mm","displacement",true);create("mask","mask");create("reliability","grade");
    create("reason","reason");create("reference","reference");
    if(ap)create("minus_asf_mm","difference",true);
    std::vector<V> rows(out.size(),V(w));V sample,errors;
    Plane local,common,external,delta;
    auto sr=phase.ds->GetSpatialRef();
    const double km=sr->IsProjected()?sr->GetLinearUnits()/1000.:0.;
    Stats disp,diff,identity;double hist[5]={},sx=0,sy=0,sxx=0,sxy=0;
    const auto stride=std::max<qint64>(1,qint64(w)*h/300000);
    for(int y=0;y<h;++y){
        ensure(progress(100LL*y/h),"Cancelled");read(y);
        for(int x=0;x<w;++x){
            int reason=why(x);if(!reason&&cc[x]!=id)reason=4;
            ++hist[reason];bool use=!reason;
            double mm=use?k*(phase[x]-ref):NAN;
            const auto* geo=phase.gt;
            double east=km*(geo[0]+(x+.5)*geo[1]+(y+.5)*geo[2]);
            double north=km*(geo[3]+(x+.5)*geo[4]+(y+.5)*geo[5]);
            if(use)local.add(east,north,mm);
            rows[0][x]=mm;rows[1][x]=use;rows[2][x]=use?grade[x]:0;
            rows[3][x]=use?5:reason;rows[4][x]=use&&o.roi.contains(x,y);
            if(use){disp.add(mm);if(sample.empty()||(qint64(y)*w+x)%stride==0)sample.push_back(mm);}
            if(ap){
                rows[5][x]=NAN;
                double a=(*ap)[x],b=1000*(*ad)[x];
                if(std::isfinite(a)&&std::isfinite(b)){
                    identity.add(b+std::abs(k)*a);sx+=a;sy+=b;sxx+=a*a;sxy+=a*b;
                    if(use){
                        double e=k*(phase[x]-cr)-(b-ar);
                        common.add(east,north,k*(phase[x]-cr));
                        external.add(east,north,b-ar);
                        delta.add(east,north,e);
                        rows[5][x]=e;diff.add(e);errors.push_back(std::abs(e));
                    }
                }
            }
        }
        for(size_t i=0;i<out.size();++i)
            ensure(out[i]->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,1,rows[i].data(),w,1,GDT_Float64,0,0)==CE_None,"Write failed");
    }
    // The reference mask contains only ones over a NoData background.
    // Store exact statistics so readers need not sample a tiny ROI.
    auto referenceBand=out.at(4)->GetRasterBand(1);
    ensure(referenceBand->SetStatistics(1,1,1,0)==CE_None,"Cannot save reference statistics");
    referenceBand->SetMetadataItem("STATISTICS_VALID_PERCENT",
        QByteArray::number(100.0*refs.size()/(double(w)*h),'g',14).constData());
    out.clear();
    for(auto v:bands){
        Raster saved(dir.filePath(v.toObject()["file"].toString()),&phase);
        spatial::inheritedGrid(saved.ds.get(),target);
    }
    double limit=o.limit>0?o.limit:std::max({0.01,std::abs(quantile(sample,.02)),std::abs(quantile(sample,.98))});
    QJsonObject qa{{"outputGrid",target},{"verifiedGridCount",bands.size()},{"observation",o.obs},{"polarization",pol},{"width",w},{"height",h},{"unit","mm"},
        {"positive","toward_satellite"},{"timeOrder","earlier_to_later"},{"mmPerRad",k},{"referenceRad",ref},
        {"referencePixels",double(refs.size())},{"component",id},{"minimumGrade",o.grade},
        {"referenceXYWH0",QJsonArray{o.roi.x(),o.roi.y(),o.roi.width(),o.roi.height()}},
        {"validPixels",disp.n},{"gridCoveragePercent",100*disp.n/(double(w)*h)},{"statistics",disp.json()},
        {"excludedInvalidQualityUnlabelledOther",QJsonArray{hist[1],hist[2],hist[3],hist[4]}},
        {"crsWkt",QString::fromUtf8(phase.ds->GetProjectionRef())},
        {"referenceMethod",o.roi.size()==QSize(1,1)?"point":"median"},
        {"reasonCounts",QJsonObject{{"invalid",hist[1]},{"lowGrade",hist[2]},{"noComponent",hist[3]},{"otherComponent",hist[4]},{"kept",disp.n}}},
        {"limitMm",limit},{"atmosphereCorrected",false},{"deramped",false}};
    double avg=0,m2=0,count=0;
    for(double& v:refs){
        v=(v-ref)*k;
        double d=v-avg;avg+=d/(++count);m2+=d*(v-avg);v=std::abs(v);
    }
    qa["referenceStdMm"]=std::sqrt(m2/count);
    qa["referenceMadMm"]=quantile(refs,.5);
    qa["referenceValidPercent"]=100.*count/o.roi.width()/o.roi.height();
    qa["plane"]=local.report();
    if(ap){
        auto n=identity.n;double den=n*sxx-sx*sx;
        ensure(den>0&&diff.n>0,"Insufficient ASF overlap or phase variance");
        double slope=(n*sxy-sx*sy)/den;
        auto cmp=diff.json();
        cmp["localPlane"]=common.report();cmp["asfPlane"]=external.report();cmp["differencePlane"]=delta.report();
        cmp["p95AbsMm"]=quantile(errors,.95);cmp["p99AbsMm"]=quantile(errors,.99);
        cmp["asfSlopeMmPerRad"]=slope;cmp["asfInterceptMm"]=(sy-slope*sx)/n;
        cmp["asfConversion"]=identity.json();cmp["asfPhase"]=o.asfPhase;cmp["asfLosM"]=o.asfLos;
        cmp["asfReferenceMm"]=ar;cmp["localCommonReferenceRad"]=cr;cmp["commonReferencePixels"]=double(asfRefs.size());
        qa["localMinusASF"]=cmp;
    }
    stage::publish(QDir(dir.path()),"displacement","LOSDisplacement",o.input,false,bands,qa);
    auto path=dir.filePath("displacement.qsar");
    auto manifest=stage::read(path);manifest["observation"]=o.obs;manifest["unit"]="mm";
    manifest["mapGrid"]=true;manifest["positive"]="toward_satellite";manifest["limitMm"]=limit;
    stage::save(path,manifest);dir.setAutoRemove(false);return path;
}
}
