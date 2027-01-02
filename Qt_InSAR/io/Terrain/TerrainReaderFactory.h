#pragma once
#include "io/Terrain/CopernicusReader.h"
#include "io/Terrain/HgtReader.h"
#include "io/Terrain/Aw3d30Reader.h"
#include "io/Terrain/AsfReader.h"
#include <QDirIterator>
#include <QSet>
#include <atomic>

namespace terrain {
struct ProductEntry {
    QString key,label,spacing,format;
};
struct ReaderRegistration {
    const ITerrainReader* reader;
    QString family,menu;
    QStringList patterns;
    QVector<ProductEntry> entries;
};
struct DirectoryItem {
    QString path;
    Identification id;
    int width=0,height=0;
    QString problem;
    bool selectable()const{return problem.isEmpty() && width>0;}
};
class TerrainReaderFactory {
public:
    // One registration per family. The generic fallback must stay last.
    static const QVector<ReaderRegistration>& registry(){
        static const CopernicusReader cop;
        static const HgtReader hgt;
        static const Aw3d30Reader aw;
        static const AsfReader asf;
        static const GenericTerrainReader generic;
        static const QVector<ReaderRegistration> list={
            {&cop,"Copernicus","Copernicus DEM",{"Copernicus_DSM_*_DEM.tif","Copernicus_DSM_*_DEM.tiff"},
             {{"cop30","GLO-30","10",{}},{"cop90","GLO-90","30",{}},{"copDGED","DGED 产品目录",{},"DGED"}}},
            {&hgt,"HGT","SRTM / NASADEM",{"*.hgt","*.hgt.zip","NASADEM_HGT_*.zip"},
             {{"srtm1","SRTMGL1","SRTMGL1",{}},{"srtm3","SRTMGL3","SRTMGL3",{}},
              {"nasadem","NASADEM","NASADEM_HGT",{}},{"hgt","通用 HGT","HGT",{}}}},
            {&aw,"AW3D30","ALOS AW3D30",{"ALPSMLC30_*_DSM.tif","ALPSMLC30_*_DSM.tiff"},
             {{"aw3d30","AW3D30","AW3D30",{}}}},
            {&asf,"ASF","ASF DEM",{"*_dem.tif","*_dem.tiff","*.dem.tif","*.dem.tiff"},
             {{"asf","ASF DEM","ASF",{}}}},
            {&generic,"generic","通用高程栅格",{"*.tif","*.tiff","*.vrt","*.img","*.asc"},{}}
        };
        return list;
    }
    static Identification identify(const QString& path,const Metadata& m){
        QFileInfo file(path);
        if(!m.evidence.family.isEmpty())return AsfReader().identify(file,m);
        for(const auto& r:registry())if(r.reader->accepts(file))return r.reader->identify(file,m);
        return {};
    }
    static QString shortName(const QString& path,const Identification& id,const QString& user={}){
        // Presentation only. Never promote a manual choice to verified provenance.
        if(id.status(user)=="user"){
            for(const auto& family:registry())if(family.family==id.reader)
                for(const auto& entry:family.entries)
                    if(entry.spacing==user)return entry.label+" · "+id.tile;
        }
        if(id.matched()){
            const auto label=id.spec.value("caption").toString();
            if(!label.isEmpty())return label;
            for(const auto& r:registry())if(r.family==id.reader)
                for(const auto& e:r.entries)
                    if(!e.spacing.isEmpty() && id.spec.value("spacingCode").toString()==e.spacing)
                        return e.label+" · "+id.tile;
            return id.title();
        }
        return QFileInfo(path).completeBaseName();
    }
    static QString compatibleProduct(const QString& key,const Identification& id){
        for(const auto& r:registry())if(r.family==id.reader)
            for(const auto& e:r.entries)if(key==e.key && id.compatible.contains(e.spacing))return e.spacing;
        return {};
    }
    static bool acceptsEntry(const QString& key,const Identification& id){
        if(key.isEmpty())return true;
        for(const auto& r:registry())for(const auto& e:r.entries)if(e.key==key)
            return id.matched() && id.reader==r.family &&
                (e.spacing.isEmpty()||id.spec.value("spacingCode").toString()==e.spacing) &&
                (e.format.isEmpty()||id.format==e.format);
        return false;
    }
    static QStringList candidates(const QString& folder){
        QStringList paths;
        for(const auto& r:registry())if(!r.entries.isEmpty())
            for(auto dir:{QDir(folder),QDir(QDir(folder).filePath("DEM"))})
                for(const auto& name:dir.entryList(r.patterns,QDir::Files))if(r.reader->accepts(QFileInfo(dir,name)))paths<<dir.absoluteFilePath(name);
        paths.removeDuplicates();
        return paths;
    }
    static QVector<DirectoryItem> scan(const QString& folder,bool recursive,const QString& key={},
                                       const std::atomic_bool* stop=nullptr){
        QVector<DirectoryItem> rows;
        if(folder.isEmpty()||!QDir(folder).exists())return rows;
        QStringList filters;
        for(const auto& r:registry())filters+=r.patterns;
        QDirIterator it(folder,filters,QDir::Files|QDir::NoSymLinks,
                        recursive?QDirIterator::Subdirectories:QDirIterator::NoIteratorFlags);
        QSet<QString> seen;
        while(it.hasNext()){
            if(stop && stop->load())break;
            it.next();
            const auto f=it.fileInfo();
            const auto path=f.canonicalFilePath();
            if(path.isEmpty()||isTerrainQuality(path)||seen.contains(path))continue;
            if(QStringList{"AUXFILES","PREVIEW","INFO"}.contains(f.dir().dirName(),Qt::CaseInsensitive))continue;
            const auto& regs=registry();
            auto owner=&regs.last();
            for(const auto& r:regs)if(r.reader->accepts(f)){owner=&r;break;}
            if(!QDir::match(owner->patterns,f.fileName()))continue;
            if(!key.isEmpty() && owner->entries.isEmpty())continue;
            seen.insert(path);
            DirectoryItem row;
            row.path=path;
            Raster raster;
            QString source=path;
            if(owner->family=="HGT" && HgtReader::archive(f.fileName())){
                auto h=HgtFiles::locate(path);
                if(!h.problem.isEmpty()){row.problem=h.problem;rows.append(row);continue;}
                source=h.source;
            }
            if(!raster.open(source))row.problem="不可读取或非单波段空间栅格";
            else{
                row.width=raster.m.w;row.height=raster.m.h;
                row.id=identify(path,raster.m);
                if(row.id.candidate()&&!row.id.matched())row.problem=row.id.errors.join("、");
                else if(!acceptsEntry(key,row.id))continue;
            }
            rows.append(row);
        }
        return rows;
    }
};
}
