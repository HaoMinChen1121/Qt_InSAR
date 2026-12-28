#pragma once
#include "CopernicusReader.h"
namespace terrain {
class TerrainReaderFactory {
public:
    static Identification identify(const QString& path,const Metadata& m){
        static const CopernicusReader cop;
        static const GenericTerrainReader generic;
        const ITerrainReader* readers[]={&cop,&generic};
        QFileInfo f(path);
        for(auto reader:readers)if(reader->accepts(f))return reader->identify(f,m);
        return {};
    }
    static QStringList candidates(const QString& folder){
        QStringList paths;
        for(auto dir:{QDir(folder),QDir(QDir(folder).filePath("DEM"))}){
            for(const auto& name:dir.entryList({"Copernicus_DSM_*_DEM.tif","Copernicus_DSM_*_DEM.tiff"},QDir::Files))
                paths<<dir.absoluteFilePath(name);
        }
        paths.removeDuplicates();
        return paths;
    }
};
}
