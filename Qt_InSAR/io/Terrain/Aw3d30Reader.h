#pragma once
#include "io/Terrain/ITerrainReader.h"
#include <QRegularExpression>

namespace terrain {
class Aw3d30Reader final:public ITerrainReader {
public:
    bool accepts(const QFileInfo& f)const override{
        return f.fileName().startsWith("ALPSMLC30_",Qt::CaseInsensitive);
    }
    static bool auxiliary(const QFileInfo& f){
        static const QRegularExpression role("_(MSK|STK)$");
        return Aw3d30Reader().accepts(f)&&role.match(f.completeBaseName().toUpper()).hasMatch();
    }
    Identification identify(const QFileInfo& f,const Metadata& m)const override{
        Identification r;
        r.reader="AW3D30";r.format="GeoTIFF";
        static const QRegularExpression re(R"(^ALPSMLC30_(([NS])([0-9]{3})([EW])([0-9]{3}))_DSM\.TIFF?$)");
        auto match=re.match(f.fileName().toUpper());
        if(!match.hasMatch()){r.errors<<"请选择 ALPSMLC30 瓦片的 DSM 主文件";return r;}
        r.tile=match.captured(1);
        int y=match.captured(3).toInt()*(match.captured(2)=="S"?-1:1);
        int x=match.captured(5).toInt()*(match.captured(4)=="W"?-1:1);
        auto check=[&](bool ok,QString label){(ok?r.passed:r.errors)<<label;};
        check(y>=-90&&y<90&&x>=-180&&x<180&&!r.tile.startsWith("S000")&&!r.tile.endsWith("W000"),"瓦片编号");
        check(m.w==3600&&m.h==3600&&m.pixelConvention=="Area","3600 × 3600 面采样");
        check(m.type=="Int16"&&m.scale==1&&m.offset==0,"Int16 原值");
        check(m.crs.endsWith("EPSG 4326"),"WGS84");
        check(m.unit.isEmpty()||QStringList{"m","meter","metre","meters","metres"}.contains(m.unit.toLower()),"高程单位");
        if(!m.vertical.isEmpty()||!m.verticalCode.isEmpty())check(m.verticalCode=="5773","垂直基准");
        auto aligned=[&](const Metadata& a){
            return a.w==3600&&a.h==3600&&std::abs(a.gt[0]-x)<1e-8&&std::abs(a.gt[3]-y-1)<1e-8
                &&std::abs(a.gt[1]-1./3600)<1e-11&&std::abs(a.gt[5]+1./3600)<1e-11
                &&std::abs(a.gt[2])<1e-13&&std::abs(a.gt[4])<1e-13;
        };
        check(aligned(m),"瓦片边界、1″ 间距及旋转");
        auto tif=[](const QString& path){
            std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(static_cast<GDALDataset*>(
                GDALOpen(path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
            return ds&&QByteArray(ds->GetDriverName())=="GTiff"&&ds->GetRasterCount()==1;
        };
        check(tif(f.absoluteFilePath()),"单波段 GeoTIFF");
        for(QString role:QStringList{"MSK","STK"}){
            QString stem="ALPSMLC30_"+r.tile+"_"+role;
            auto names=f.dir().entryList({stem+".tif",stem+".tiff"},QDir::Files);
            QString state="缺失";
            if(names.size()>1)state="同名冲突，未关联";
            else if(names.size()==1){
                Raster side;
                auto path=f.dir().filePath(names.first());
                auto& a=side.m;
                if(side.open(path)&&tif(path)&&a.crs==m.crs&&a.pixelConvention=="Area"&&aligned(a)
                    &&a.type=="Byte"&&a.scale==1&&a.offset==0){
                    state="已对齐 · UInt8";
                    r.assets<<names.first();
                }else state="格式或网格异常，未关联";
            }
            r.qualityLayers.insert(role,state);
        }
        r.spec={{"name","ALOS AW3D30"},{"spacingCode","AW3D30"},{"provider","JAXA / ALOS PRISM"},
                {"surface","DSM"},{"horizontalEPSG",4326},{"latitudeArcSeconds",1},{"model","EGM96"},
                {"verticalEPSG",5773},{"heightType","orthometric"},{"unit","m"},{"ruleVersion","6.6.2.5"},
                {"reference","https://www.eorc.jaxa.jp/ALOS/en/aw3d30/"}};
        return r;
    }
};
}
