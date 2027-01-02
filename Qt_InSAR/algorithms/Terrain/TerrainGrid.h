#pragma once
#include "io/Terrain/TerrainReaderFactory.h"
#include "domain/terrain/VerticalDecision.h"

class TerrainGrid {
    std::unique_ptr<terrain::Raster> dem,grid;
    TerrainProfile profile;
    bool gridDeclared=false;
    QJsonObject preflight,identity,decisionRecord;
    bool inspectCoverage(const terrain::Raster& input){
        auto& src=input.horizontal();
        auto& dst=grid->horizontal();
        const bool same=src.IsSame(&dst);
        OGRCoordinateTransformationOptions opts;
        if(!opts.SetBallparkAllowed(false)||!opts.SetOnlyBest(true))return false;
        std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>
            transform(same?nullptr:OGRCreateCoordinateTransformation(&src,&dst,opts),OCTDestroyCoordinateTransformation);
        if(!same&&!transform)return false;
        const auto& m=input.m;
        auto bounds=[](const terrain::Metadata& r){
            std::array<double,4> b{INFINITY,INFINITY,-INFINITY,-INFINITY};
            for(double i:{.5,r.w-.5})for(double j:{.5,r.h-.5}){
                auto g=r.gt;
                double x=g[0]+i*g[1]+j*g[2],y=g[3]+i*g[4]+j*g[5];
                b[0]=std::min(b[0],x);b[1]=std::min(b[1],y);
                b[2]=std::max(b[2],x);b[3]=std::max(b[3],y);
            }
            return b;
        };
        if(same){
            auto a=bounds(m),b=bounds(grid->m);
            if((!grid->cyclic&&(a[0]>b[2]||a[2]<b[0]))||a[1]>b[3]||a[3]<b[1]){
                preflight={{"status","disjoint"}};
                return false;
            }
        }
        int total=0,hits=0,usable=0;
        QJsonObject example;
        for(int j=0;j<std::min(5,m.h);++j)for(int i=0;i<std::min(5,m.w);++i){
            int col=int(std::round(double(m.w-1)*i/std::min(4,m.w-1)));
            int row=int(std::round(double(m.h-1)*j/std::min(4,m.h-1)));
            double x=m.gt[0]+(col+.5)*m.gt[1]+(row+.5)*m.gt[2];
            double y=m.gt[3]+(col+.5)*m.gt[4]+(row+.5)*m.gt[5];
            ++total;
            double gx=x,gy=y,z=0,n=0,raw=0,h=0;
            int ok=0;
            if(transform&&(!transform->Transform(1,&gx,&gy,&z,&ok)||!ok))continue;
            if(!grid->atNative(gx,gy,n)||std::abs(n)>200)continue;
            ++hits;
            if(!input.atNative(x,y,raw)||!terrain::VerticalReference::convert(profile,raw,n,h)||h< -500||h>9000)continue;
            ++usable;
            if(example.isEmpty()||(col==m.w/2&&row==m.h/2))
                example={{"row1",row+1},{"column1",col+1},{"sourceM",raw*profile.metres},{"offsetM",n},{"ellipsoidM",h}};
        }
        preflight={{"scope","sampleCentres"},{"gridCoveragePercent",100.*hits/total},{"jointCoveragePercent",100.*usable/total},{"samples",total},{"gridHits",hits},{"usable",usable},{"example",example},
            {"status",hits==0?"inconclusive":hits==total?"sampled":"partial"}};
        return !input.ioError&&!grid->ioError;
    }
    mutable qint64 valid=0,missing=0,missingGrid=0;
    mutable qint64 invalidHeight=0;
    bool query(bool projected,double x,double y,double z,double& height,QJsonObject* trace=nullptr,double* original=nullptr,int column=-1,int row=-1)const{
        double raw=0,n=0;
        auto fail=[&](const char* code){
            if(trace)(*trace)["status"]=code;
            return false;
        };
        if(!dem||!(column>=0?dem->atPixel(column,row,raw):dem->sample(projected,x,y,z,raw))){++missing;return fail(failed()?"ioError":"noDEM");}
        if(trace)(*trace)["sourceM"]=raw*profile.metres;
        if(grid&&!grid->sample(projected,x,y,z,n)){++missingGrid;return fail(failed()?"ioError":"noGrid");}
        if(trace)(*trace)["offsetM"]=n;
        if(std::abs(n)>200){++missingGrid;return fail("invalidOffset");}
        double h=0;
        if(!terrain::VerticalReference::convert(profile,raw,n,h)||h< -500||h>9000){
            ++invalidHeight;return fail("invalidHeight");
        }
        if(trace){
            double back=0;
            if(!terrain::VerticalReference::convert(profile,h,n,back,true)){++invalidHeight;return fail("inverseFailed");}
            (*trace)["restoredM"]=back*profile.metres;
            (*trace)["closureM"]=std::abs(back-raw)*profile.metres;
            (*trace)["ellipsoidM"]=h;
            (*trace)["status"]="ok";
        }
        if(original)*original=raw*profile.metres;
        height=h;++valid;return true;
    }
public:
    QJsonObject inspectMapPoint(double x,double y)const{
        QJsonObject point;
        double h=0;query(true,x,y,0,h,&point);
        return point;
    }
    QString crs;
    QString issue;
    QJsonObject gridIdentity()const{return identity;}
    bool needsReview=false;
    QJsonObject coverage()const{return preflight;}
    QString preview()const{
        if(preflight.isEmpty())return {};
        if(preflight["status"]=="disjoint")return QStringLiteral("改正格网与 DEM 采样范围不相交，请更换格网。");
        QString text=QStringLiteral("改正格网抽检命中 %1 / %2，联合有效 %3。抽检不能保证全域覆盖。")
            .arg(preflight["gridHits"].toInt()).arg(preflight["samples"].toInt()).arg(preflight["usable"].toInt());
        auto e=preflight["example"].toObject();
        if(!e.isEmpty())text+=QStringLiteral("\n第 %1 行第 %2 列，输入 %3 米，改正量 %4 米，椭球高 %5 米。")
            .arg(e["row1"].toInt()).arg(e["column1"].toInt())
            .arg(e["sourceM"].toDouble(),0,'f',3).arg(e["offsetM"].toDouble(),0,'f',3).arg(e["ellipsoidM"].toDouble(),0,'f',3);
        else text+=QStringLiteral("\n未找到联合有效样点，请核对目标区域。");
        return text;
    }
    bool open(const QString& path,const TerrainProfile& p,const OGRSpatialReference* map=nullptr){
        decisionRecord={};identity=QJsonObject();issue.clear();preflight=QJsonObject();needsReview=false;crs.clear();gridDeclared=false;dem.reset();grid.reset();invalidHeight=valid=missing=missingGrid=0;profile=p;
        if(!p.ready()||terrain::isTerrainQuality(path)||terrain::GeoidCatalog::reserved(path)||terrain::GeoidCatalog::identify(path))return false;
        auto input=std::make_unique<terrain::Raster>();
        if(!input->open(path,map)||!input->m.evidence.allows(p))return false;
        const auto decision=terrain::VerticalDecision::resolve(input->m,terrain::TerrainReaderFactory::identify(path,input->m));
        if(!decision.accepts(p)){
            issue=decision.problem.isEmpty()?QStringLiteral("输入基准或单位与交付高程不一致"):decision.problem;
            return false;
        }
        if(decision.locked)profile.gridBlocked=true;
        if(p.needsGrid()){
            if(terrain::isTerrainQuality(p.grid))return false;
            if(path==p.grid || (QFileInfo(path).exists() && QFileInfo(path)==QFileInfo(p.grid)))return false;
            grid=std::make_unique<terrain::Raster>();
            if(!grid->open(p.grid,map)){issue="无法读取格网，请检查文件、单波段结构和水平坐标系。";return false;}
            auto u=grid->m.unit.toLower().trimmed();
            if(!u.isEmpty()&&!QStringList{"m","metre","meter","metres","meters"}.contains(u)){issue="改正格网必须使用米。";return false;}
            if(!grid->matchesGrid(p.datum,gridDeclared,p.grid,identity)||(grid->m.evidence.protectedHeight()&&identity["evidence"]!="referenceGTiff")){
                issue="格网模型、改正类型、方向或处理历史存在冲突，请更换格网。";return false;
            }
            grid->cyclic=identity["evidence"].toString().startsWith("reference")&&
                grid->horizontal().IsGeographic()&&std::abs(grid->m.gt[1]*grid->m.w-360.)<1e-6;
            if(!inspectCoverage(*input))return false;
            if(!gridDeclared&&!p.reviewed()){needsReview=true;return false;}
        }
        decisionRecord=decision.record(profile,identity["sha256"].toString());
        if(grid&&identity["sha256"].toString().isEmpty())decisionRecord["gridSource"]="custom";
        crs=input->m.crs;dem=std::move(input);return true;
    }
    bool sample(double x,double y,double z,double& h)const{return query(false,x,y,z,h);}
    bool mapPair(int column,int row,double x,double y,double& original,double& h)const{return query(true,x,y,0,h,nullptr,&original,column,row);}
    bool mapHeight(double x,double y,double& h)const{return query(true,x,y,0,h);}
    bool failed()const{return (dem && dem->ioError) || (grid && grid->ioError);}
    QJsonObject report()const{
        auto o=profile.json();
        if(!preflight.isEmpty())o["gridPreflight"]=preflight;
        o["verticalDecision"]=decisionRecord;
        o["verticalContext"]=terrain::VerticalReference::context(profile);
        o["gridIdentity"]=identity;
        o["gridEvidence"]=identity["evidence"].toString("none");
        if(dem){o["input"]=dem->m.json();o["tileReads"]=double(dem->loads());o["cachedTiles"]=int(dem->resident());}
        if(grid)o["grid"]=grid->m.json();
        o["invalidHeight"]=double(invalidHeight);
        const auto attempts=valid+missing+missingGrid+invalidHeight;
        if(attempts)o["querySuccessPercent"]=100.*valid/attempts;
        o["validQueries"]=double(valid);o["missingDEM"]=double(missing);
        o["missingCorrection"]=double(missingGrid);o["ioError"]=failed();
        return o;
    }
};
