#pragma once
#include "io/Terrain/ITerrainReader.h"
#include "domain/terrain/TerrainSpecifications.h"
#include <QRegularExpression>
namespace terrain {
class CopernicusReader final:public ITerrainReader {
public:
    bool accepts(const QFileInfo& f)const override{
        return f.fileName().startsWith("Copernicus_DSM_",Qt::CaseInsensitive);
    }
    Identification identify(const QFileInfo& f,const Metadata& m)const override{
        Identification r;
        r.reader="Copernicus";
        static const QRegularExpression re(
            R"(^Copernicus_DSM_(COG_)?(10|30)_([NS])([0-9]{2})_00_([EW])([0-9]{3})_00_DEM\.tiff?$)",
            QRegularExpression::CaseInsensitiveOption);
        const auto match=re.match(f.fileName().toUpper());
        if(!match.hasMatch()){
            r.errors<<"不支持的命名或辅助文件，请选择 GLO-30/90 的主高程 TIFF";
            return r;
        }
        const bool cog=!match.captured(1).isEmpty();
        const auto spec=specification(match.captured(2));
        if(!spec){r.errors<<"无匹配规格";return r;}
        r.spec=spec->json();
        r.format=cog?"COG":"DGED";
        r.tile=match.captured(3)+match.captured(4)+match.captured(5)+match.captured(6);
        int y=match.captured(4).toInt()*(match.captured(3)=="S"?-1:1);
        int x=match.captured(6).toInt()*(match.captured(5)=="W"?-1:1);
        auto check=[&](bool ok,QString label){(ok?r.passed:r.errors)<<label;};
        check(y>=-90&&y<90&&x>=-180&&x<180&&!(y==0&&match.captured(3)=="S")&&
              !(x==0&&match.captured(5)=="W"),"瓦片编号");
        int nx=spec->longitudeIntervals(y),ny=spec->latitudeIntervals;
        check(m.w==nx+int(!cog)&&m.h==ny+int(!cog),QString("尺寸 %1×%2").arg(nx+!cog).arg(ny+!cog));
        auto a=m.gt;
        check(std::abs(a[1]-1./nx)<1e-11&&std::abs(a[5]+1./ny)<1e-11&&
              std::abs(a[2])<1e-13&&std::abs(a[4])<1e-13,"间距及旋转");
        check(std::abs(a[0]+.5*(a[1]+a[2])-x)<1e-8 &&
              std::abs(a[3]+.5*(a[4]+a[5])-y-1)<1e-8,"左上像元中心");
        check(m.pixelConvention=="Point","Point 点采样");
        check(m.type=="Float32" && m.scale==1 && m.offset==0,"Float32 原值");
        if(!m.unit.isEmpty())check(QStringList{"m","meter","metre","meters","metres"}.contains(m.unit.trimmed().toLower()),"波段单位");
        if(!m.vertical.isEmpty()||!m.verticalCode.isEmpty())check(m.verticalCode=="3855","文件垂直声明");
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(f.absoluteFilePath().toUtf8().constData(),GA_ReadOnly)),GDALClose);
        if(!ds||!ds->GetSpatialRef()){r.errors<<"无法核查 CRS";return r;}
        OGRSpatialReference s(*ds->GetSpatialRef()),wgs;
        if(s.IsCompound())s.StripVertical();
        s.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        wgs.importFromEPSG(4326);
        wgs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
        check(s.IsSame(&wgs),"WGS84 二维");
        check(QString::fromUtf8(ds->GetDriverName())=="GTiff","GeoTIFF");
        if(cog){
            const char* layout=ds->GetMetadataItem("LAYOUT","IMAGE_STRUCTURE");
            check(layout && QByteArray(layout)=="COG","GDAL COG 布局");
        }else{
            const auto base=f.completeBaseName().chopped(4);
            QDir root=f.dir();
            if(root.dirName().compare("DEM",Qt::CaseInsensitive)==0)root.cdUp();
            const QString xml=base+".xml";
            if(QFileInfo(root.filePath(xml)).isFile())r.assets<<xml;
            for(QString role:QStringList{"HEM","EDM","FLM","WBM"}){
                auto rel="AUXFILES/"+base+"_"+role+".tif";
                if(QFileInfo(root.filePath(rel)).isFile())r.assets<<rel;
            }
        }
        return r;
    }
};
}
