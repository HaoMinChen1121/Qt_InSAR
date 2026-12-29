#pragma once
#include "domain/spatial/ReferenceModel.h"
#include "domain/terrain/HeightEvidence.h"
#include "domain/terrain/VerticalReference.h"
#include <gdal_priv.h>
#include <ogr_spatialref.h>
#include <memory>
#include <vector>
#include <list>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <QFile>
#include "domain/terrain/GeoidCatalog.h"
#include <QJsonArray>

// Each processing worker owns its dataset, transforms and bounded LRU.
namespace terrain {
struct Metadata {
    HeightEvidence evidence;
    spatial::ReferenceModel referenceModel;
    QString xyUnit,crs,unit,vertical,verticalCode,type,pixelConvention;
    int w=0,h=0;
    double gt[6]{},scale=1,offset=0,noData=0;
    bool hasNoData=false;
    QJsonObject json() const {
        QJsonArray geo;for(double x:gt)geo.append(x);
        QJsonObject obj{{"xyUnit",xyUnit},{"crs",crs},{"width",w},{"height",h},{"affine",geo},{"scale",scale},
            {"offset",offset},{"type",type},{"unit",unit},{"vertical",vertical},
            {"verticalEPSG",verticalCode},{"pixelConvention",pixelConvention}};
        if(hasNoData)obj["noData"]=std::isfinite(noData)?QJsonValue(noData):QJsonValue("NaN");
        return obj;
    }
};
class Raster {
    using CT=std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>;
    std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds{nullptr,GDALClose};
    CT fromEarth{nullptr,OCTDestroyCoordinateTransformation},fromMap{nullptr,OCTDestroyCoordinateTransformation};
    OGRSpatialReference native;
    double inv[6]{};
    static constexpr int side=256,capacity=64;
    struct Tile {int width;std::vector<double> z;};
    using List=std::list<std::pair<quint64,Tile>>;
    mutable List tiles;
    mutable std::unordered_map<quint64,List::iterator> index;
    mutable quint64 last=~quint64(0);
    mutable const Tile* recent=nullptr;
    mutable qint64 reads=0;
    bool same=false;
    const Tile* tile(int x,int y)const {
        const quint64 key=(quint64(y/side)<<32)|quint64(x/side);
        if(key==last)return recent;
        auto it=index.find(key);
        if(it!=index.end())tiles.splice(tiles.begin(),tiles,it->second);
        else{
            int x0=x-x%side,y0=y-y%side;
            int w=std::min(side,m.w-x0),h=std::min(side,m.h-y0);
            auto b=ds->GetRasterBand(1);
            Tile t{w,std::vector<double>(w*h)};
            if(b->RasterIO(GF_Read,x0,y0,w,h,t.z.data(),w,h,GDT_Float64,0,0)!=CE_None){ioError=true;return nullptr;}
            std::vector<unsigned char> mask;
            if(!(b->GetMaskFlags()&GMF_ALL_VALID)){
                mask.resize(w*h);
                auto mb=b->GetMaskBand();
                if(!mb || mb->RasterIO(GF_Read,x0,y0,w,h,mask.data(),w,h,GDT_Byte,0,0)!=CE_None){
                    ioError=true;return nullptr;
                }
            }
            for(int i=0;i<w*h;++i){
                double& v=t.z[i];
                if((!mask.empty() && !mask[i]) || (m.hasNoData && v==m.noData))v=NAN;
                else v=v*m.scale+m.offset;
            }
            if(tiles.size()>=capacity){index.erase(tiles.back().first);tiles.pop_back();}
            tiles.emplace_front(key,std::move(t));index.emplace(key,tiles.begin());++reads;
        }
        last=key;recent=&tiles.front().second;return recent;
    }
public:
    Metadata m;
    bool cyclic=false;
    bool matchesGrid(const QString& datum,bool& declared,const QString& path,QJsonObject& info)const{
        declared=false;
        QString model,type,direction;
        auto merge=[](QString& dst,const char* src){
            if(!src)return true;
            auto v=QString::fromUtf8(src).trimmed().toUpper();
            if(v.isEmpty())return true;
            if(!dst.isEmpty()&&dst!=v)return false;
            dst=v;return true;
        };
        for(auto obj:{static_cast<GDALMajorObject*>(ds.get()),static_cast<GDALMajorObject*>(ds->GetRasterBand(1))}){
            if(!merge(model,obj->GetMetadataItem("GEOID_MODEL"))||
               !merge(type,obj->GetMetadataItem("CORRECTION_TYPE"))||
               !merge(direction,obj->GetMetadataItem("CORRECTION_DIRECTION")))return false;
        }
        const auto stem=QFileInfo(path).completeBaseName().toUpper();
        const auto match=QRegularExpression("(?:^|[^A-Z0-9])EGM[-_]?(2008|08|96)(?:$|[^0-9])").match(stem);
        QString hint;
        if(match.hasMatch())hint=match.captured(1)=="96"?"EGM96":"EGM2008";
        const auto ref=GeoidCatalog::identify(path);
        const bool verified=ref!=nullptr;
        if(!ref&&GeoidCatalog::reserved(path))return false;
        if(ref&&(datum!=ref->model||GeoidCatalog::external(path)||m.scale!=1||m.offset!=0||
           QString::fromUtf8(ds->GetDriverName())!=(ref->gtx?"GTX":"GTiff")))return false;
        const auto epsg=ds->GetMetadataItem("target_crs_epsg_code");
        if(epsg&&((QString::fromUtf8(epsg)=="3855"&&datum!="EGM2008")||
                   (QString::fromUtf8(epsg)=="5773"&&datum!="EGM96")))return false;
        if(!VerticalReference::tags(datum,model,type,direction))return false;
        if(verified){model=ref->model;type="N";direction="ADD";}
        declared=verified||(!model.isEmpty()&&!type.isEmpty()&&!direction.isEmpty()&&!m.unit.trimmed().isEmpty());
        info={{"model",model},{"filenameHint",hint},{"type",type},{"direction",direction},
              {"unit",verified?QString("m"):m.unit},{"evidence",verified?(ref->gtx?"referenceGTX":"referenceGTiff"):declared?"declared":"manual"}};
        if(ref){
            info["sha256"]=QString::fromLatin1(ref->digest);
            info["referenceFile"]=ref->file;info["spacing"]=ref->spacing;
            info["sourceUrl"]=ref->url();
        }
        return true;
    }
    mutable bool ioError=false;
    qint64 loads()const{return reads;}
    size_t resident()const{return tiles.size();}
    bool open(const QString& path,const OGRSpatialReference* map=nullptr){
        GDALAllRegister();
        ds.reset(static_cast<GDALDataset*>(GDALOpen(path.toUtf8().constData(),GA_ReadOnly)));
        if(!ds || ds->GetRasterCount()!=1 || !ds->GetSpatialRef() ||
           ds->GetGeoTransform(m.gt)!=CE_None || !GDALInvGeoTransform(m.gt,inv))return false;
        native=*ds->GetSpatialRef();
        m.referenceModel=spatial::ReferenceModel::describe(&native,spatial::Role::Product,spatial::Origin::Dataset,spatial::Location::Affine);
        auto str=[](const char* v){return v?QString::fromUtf8(v):QString();};
        if(native.IsCompound()){
            m.vertical=str(native.GetAttrValue("VERT_CS"));
            m.verticalCode=str(native.GetAuthorityCode("VERT_CS"));
            if(native.StripVertical()!=OGRERR_NONE)return false;
        }else if(native.GetAxesCount()==3){
            m.vertical="3D / ellipsoidal";
            if(native.DemoteTo2D(nullptr)!=OGRERR_NONE)return false;
        }
        if(!native.IsProjected() && !native.IsGeographic())return false;
        native.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        const char* u=nullptr;
        if(native.IsProjected())native.GetLinearUnits(&u);else native.GetAngularUnits(&u);
        m.xyUnit=str(u);
        m.crs=str(native.GetName())+" "+str(native.GetAuthorityName(nullptr))+" "+str(native.GetAuthorityCode(nullptr));
        auto b=ds->GetRasterBand(1);
        m.w=b->GetXSize();m.h=b->GetYSize();
        if(m.w<2 || m.h<2 || GDALDataTypeIsComplex(b->GetRasterDataType()))return false;
        m.type=str(GDALGetDataTypeName(b->GetRasterDataType()));
        m.pixelConvention=str(ds->GetMetadataItem("AREA_OR_POINT"));
        m.unit=str(b->GetUnitType());m.scale=b->GetScale();m.offset=b->GetOffset();
        m.evidence=HeightEvidence{};
        auto& ev=m.evidence;
        ev.read(path);
        for(auto tag:{"DEM_SOURCE","VERTICAL_DATUM","HEIGHT_REFERENCE","GEOID_CORRECTION","GEOID_CORRECTION_APPLIED"}){
            ev.field(tag,str(ds->GetMetadataItem(tag)));
            ev.field(tag,str(b->GetMetadataItem(tag)));
        }
        if(m.vertical=="3D / ellipsoidal")ev.ellipsoid=true;
        else if(!m.vertical.isEmpty()||!m.verticalCode.isEmpty())ev.orthometric=true;
        const bool nonMetric=!m.unit.isEmpty()&&!QStringList{"m","metre","meter","meters","metres"}.contains(m.unit.trimmed().toLower());
        if(ev.protectedHeight()&&(nonMetric||m.scale!=1||m.offset!=0))ev.bad=true;
        int has=0;m.noData=b->GetNoDataValue(&has);m.hasNoData=has!=0;
        OGRSpatialReference earth;
        if(earth.importFromEPSG(4978)!=OGRERR_NONE)return false;
        OGRCoordinateTransformationOptions opt;
        if(!opt.SetBallparkAllowed(false)||!opt.SetOnlyBest(true))return false;
        fromEarth.reset(OGRCreateCoordinateTransformation(&earth,&native,opt));
        if(map){
            OGRSpatialReference src(*map);src.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            same=src.IsSame(&native);
            if(!same)fromMap.reset(OGRCreateCoordinateTransformation(&src,&native,opt));
            if(!same && !fromMap)return false;
        }
        return bool(fromEarth);
    }
    bool sample(bool projected,double x,double y,double z,double& value)const{
        auto tr=projected?fromMap.get():fromEarth.get();
        int ok=0;
        if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z))return false;
        if(!(projected && same) && (!tr || !tr->Transform(1,&x,&y,&z,&ok)||!ok))return false;
        if(!std::isfinite(x)||!std::isfinite(y))return false;
        return atNative(x,y,value);
    }
    const OGRSpatialReference& horizontal()const{return native;}
    bool atNative(double x,double y,double& value)const{
        double u=inv[0]+inv[1]*x+inv[2]*y-.5,v=inv[3]+inv[4]*x+inv[5]*y-.5;
        if(std::abs(u-std::round(u))<1e-8)u=std::round(u);
        if(std::abs(v-std::round(v))<1e-8)v=std::round(v);
        if(cyclic){
            u=std::fmod(u,double(m.w));
            if(u<0)u+=m.w;
            if(u==m.w)u=0;
        }
        if(!(u>=0 && v>=0 && (cyclic?u<m.w:u<=m.w-1) && v<=m.h-1))return false;
        int i=cyclic?int(u):std::min(int(u),m.w-2),j=std::min(int(v),m.h-2);
        value=0;
        for(int b=0;b<2;++b)for(int a=0;a<2;++a){
            double weight=(a?u-i:1-(u-i))*(b?v-j:1-(v-j));
            if(weight==0)continue;
            const int column=(i+a)%m.w;
            const auto t=tile(column,j+b);
            if(!t)return false;
            double q=t->z[((j+b)%side)*t->width+column%side];
            if(!std::isfinite(q))return false;
            value+=weight*q;
        }
        return std::isfinite(value);
    }
};
}

class TerrainGrid {
    std::unique_ptr<terrain::Raster> dem,grid;
    TerrainProfile profile;
    bool gridDeclared=false;
    QJsonObject preflight,identity;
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
        preflight={{"samples",total},{"gridHits",hits},{"usable",usable},{"example",example},
            {"status",hits==0?"inconclusive":hits==total?"sampled":"partial"}};
        return !input.ioError&&!grid->ioError;
    }
    mutable qint64 valid=0,missing=0,missingGrid=0;
    bool query(bool projected,double x,double y,double z,double& height)const{
        double raw=0,n=0;
        if(!dem || !dem->sample(projected,x,y,z,raw)){++missing;return false;}
        if(grid && (!grid->sample(projected,x,y,z,n) || std::abs(n)>200)){++missingGrid;return false;}
        if(!terrain::VerticalReference::convert(profile,raw,n,height)){++missing;return false;}
        if(!(height>=-500 && height<=9000)){++missing;return false;}
        ++valid;return true;
    }
public:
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
        identity=QJsonObject();issue.clear();preflight=QJsonObject();needsReview=false;crs.clear();gridDeclared=false;dem.reset();grid.reset();valid=missing=missingGrid=0;profile=p;
        if(!p.ready()||terrain::isTerrainQuality(path)||terrain::GeoidCatalog::reserved(path)||terrain::GeoidCatalog::identify(path))return false;
        auto input=std::make_unique<terrain::Raster>();
        if(!input->open(path,map)||!input->m.evidence.allows(p))return false;
        auto code=input->m.verticalCode;
        if((code=="3855"&&p.datum!="EGM2008")||(code=="5773"&&p.datum!="EGM96")||
           (code=="5737"&&p.datum!="normal"))return false;
        if(input->m.evidence.protectedHeight())profile.gridBlocked=true;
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
        crs=input->m.crs;dem=std::move(input);return true;
    }
    bool sample(double x,double y,double z,double& h)const{return query(false,x,y,z,h);}
    bool mapHeight(double x,double y,double& h)const{return query(true,x,y,0,h);}
    bool failed()const{return (dem && dem->ioError) || (grid && grid->ioError);}
    QJsonObject report()const{
        auto o=profile.json();
        if(!preflight.isEmpty())o["gridPreflight"]=preflight;
        o["verticalContext"]=terrain::VerticalReference::context(profile);
        o["gridIdentity"]=identity;
        o["gridEvidence"]=identity["evidence"].toString("none");
        if(dem){o["input"]=dem->m.json();o["tileReads"]=double(dem->loads());o["cachedTiles"]=int(dem->resident());}
        if(grid)o["grid"]=grid->m.json();
        o["validQueries"]=double(valid);o["missingDEM"]=double(missing);
        o["missingCorrection"]=double(missingGrid);o["ioError"]=failed();
        return o;
    }
};
