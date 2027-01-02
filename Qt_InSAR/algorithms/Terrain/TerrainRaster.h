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
    // A worker owns the raster. Keep values, never pointers into evictable tiles.
    mutable int cellX=-1,cellY=-1;
    mutable double cell[4]{};
    mutable unsigned cellMask=0;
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
        cellX=cellY=-1;index.clear();tiles.clear();recent=nullptr;last=~quint64(0);reads=0;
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
    bool atPixel(int i,int j,double& value)const{
        if(i<0||j<0||i>=m.w||j>=m.h)return false;
        auto t=tile(i,j);
        if(!t)return false;
        value=t->z[(j%side)*t->width+i%side];
        return std::isfinite(value);
    }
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
        if(i!=cellX||j!=cellY){
            cellMask=0;
            cellX=i;cellY=j;
        }
        value=0;
        for(int b=0;b<2;++b)for(int a=0;a<2;++a){
            double weight=(a?u-i:1-(u-i))*(b?v-j:1-(v-j));
            if(weight==0)continue;
            int k=b*2+a;
            if(!(cellMask&(1u<<k))){
                int c=(i+a)%m.w;
                auto t=tile(c,j+b);
                if(!t)return false;
                cell[k]=t->z[((j+b)%side)*t->width+c%side];
                cellMask|=1u<<k;
            }
            double q=cell[k];
            if(!std::isfinite(q))return false;
            value+=weight*q;
        }
        return std::isfinite(value);
    }
};
}
