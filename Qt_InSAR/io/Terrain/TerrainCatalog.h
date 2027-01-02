#pragma once
#include "io/Terrain/TerrainReaderFactory.h"
#include "domain/terrain/VerticalDecision.h"
#include <QSaveFile>
#include <QJsonDocument>
#include <QStandardPaths>

namespace terrain {
struct CatalogBounds{
    double west=0,south=0,east=0,north=0;
    bool valid()const{
        return west>=-180&&west<=180&&east>=-180&&east<=180&&south>=-90&&south<=north&&north<=90;
    }
    bool intersects(const CatalogBounds& b)const{
        if(!valid()||!b.valid()||north<b.south||south>b.north)return false;
        if(west>east&&b.west>b.east)return true;
        if(west>east)return b.east>=west||b.west<=east;
        if(b.west>b.east)return east>=b.west||west<=b.east;
        return (west<=b.east&&east>=b.west)||(west==-180&&b.east==180)||(east==180&&b.west==-180);
    }
    QJsonArray json()const{return {west,south,east,north};}
    static CatalogBounds read(const QJsonArray& a){
        return {a.at(0).toDouble(999),a.at(1).toDouble(999),a.at(2).toDouble(999),a.at(3).toDouble(999)};
    }
    static QJsonArray footprint(Raster& r){
        auto src=r.horizontal();OGRSpatialReference dst;
        if(dst.importFromEPSG(4326)!=OGRERR_NONE)return {};
        src.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        dst.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        OGRCoordinateTransformationOptions opts;
        if(!opts.SetBallparkAllowed(false)||!opts.SetOnlyBest(true))return {};
        std::unique_ptr<OGRCoordinateTransformation,decltype(&OCTDestroyCoordinateTransformation)>
            tr(OGRCreateCoordinateTransformation(&src,&dst,opts),OCTDestroyCoordinateTransformation);
        if(!tr)return {};
        double l=1e100,b=1e100,h=-1e100,t=-1e100;
        for(int i:{0,r.m.w})for(int j:{0,r.m.h}){
            double x,y;GDALApplyGeoTransform(r.m.gt,i,j,&x,&y);
            l=std::min(l,x);b=std::min(b,y);h=std::max(h,x);t=std::max(t,y);
        }
        CatalogBounds box;
        if(!tr->TransformBounds(l,b,h,t,&box.west,&box.south,&box.east,&box.north,41))return {};
        if(box.east-box.west>=360){box.west=-180;box.east=180;}
        else{
            if(box.west< -180)box.west+=360;
            if(box.east>180)box.east-=360;
        }
        if(box.south< -90&&box.south> -90.1)box.south=-90;
        if(box.north>90&&box.north<90.1)box.north=90;
        return box.valid()?box.json():QJsonArray{};
    }
};
struct TerrainCatalog {
    QJsonArray rows;
    QString root,error;
    static QString storage(){
        return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/terrain-catalog-v1.json";
    }
    static TerrainCatalog scan(QString dir,const std::atomic_bool& stop){
        TerrainCatalog out;
        QFileInfo folder(dir);
        if(dir.isEmpty()||!folder.isDir()||!folder.isReadable()){out.error="无法访问目录，保留原索引";return out;}
        out.root=folder.canonicalFilePath();
        auto files=TerrainReaderFactory::scan(out.root,true,{},&stop);
        for(const auto& item:files){
            if(stop.load())break;
            if(GeoidCatalog::reserved(item.path)||GeoidCatalog::identify(item.path))continue;
            QJsonObject row{{"path",item.path},{"name",TerrainReaderFactory::shortName(item.path,item.id)},
                {"reader",item.id.reader},{"stamp",TerrainProfile::key(item.path)},{"problem",item.problem},
                {"width",item.width},{"height",item.height}};
            if(item.selectable()){
                auto source=item.path;
                if(HgtReader::archive(QFileInfo(source).fileName()))source=HgtFiles::locate(source).source;
                Raster raster;
                if(raster.open(source)){
                    auto decision=VerticalDecision::resolve(raster.m,item.id);
                    row["bounds"]=CatalogBounds::footprint(raster);
                    row["datum"]=decision.delivery;row["crs"]=raster.m.crs;
                    row["warning"]=decision.problem;
                }else row["problem"]="无法复读源文件";
            }
            out.rows.append(row);
        }
        if(stop.load()){out.rows={};out.error="已取消，原索引保留";}
        else if(!QFileInfo(out.root).isDir())out.error="目录不可用，原索引保留";
        return out;
    }
    bool save(QString file=storage())const{
        if(!error.isEmpty()||root.isEmpty()||!QDir().mkpath(QFileInfo(file).absolutePath()))return false;
        QSaveFile f(file);
        auto bytes=QJsonDocument(QJsonObject{{"schema",1},{"root",root},{"rows",rows}}).toJson(QJsonDocument::Compact);
        return f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit();
    }
    static TerrainCatalog load(QString file=storage()){
        TerrainCatalog out;QFile f(file);
        if(!f.exists())return out;
        if(f.open(QIODevice::ReadOnly)){
            auto o=QJsonDocument::fromJson(f.readAll()).object();
            if(o["schema"]==1&&o["rows"].isArray()&&QDir::isAbsolutePath(o["root"].toString())){
                out.root=o["root"].toString();out.rows=o["rows"].toArray();return out;
            }
        }
        out.error="索引损坏或不可读，请重新选择目录";return out;
    }
    static bool current(QString path,QString stamp){
        return QFileInfo(path).isFile()&&TerrainProfile::key(path)==stamp;
    }
};
}
