#pragma once
#include "io/Terrain/ITerrainReader.h"
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QFile>
#include <cpl_vsi.h>
#include <cpl_string.h>

namespace terrain {
struct HgtFiles {
    QString source,member,container,problem;
    QStringList nearby;
    bool zipped=false;

    QString outputName()const{
        if(container.endsWith(".hgt",Qt::CaseInsensitive))return container.left(container.size()-4);
        return container;
    }
    static HgtFiles locate(const QString& file){
        HgtFiles h;
        QFileInfo f(file);
        h.zipped=f.suffix().toLower()=="zip";
        if(!h.zipped){
            h.container=f.dir().dirName();
            h.member=f.fileName();
            h.source=f.absoluteFilePath();
            h.nearby=f.dir().entryList({f.fileName().left(7)+".num",f.fileName().left(7)+".swb"},QDir::Files);
            return h;
        }
        h.container=f.completeBaseName();
        auto root="/vsizip/{"+f.absoluteFilePath()+"}/";
        char** names=VSIReadDirEx(root.toUtf8().constData(),129);
        for(int i=0;names && names[i];++i){
            QString name=QString::fromUtf8(names[i]);
            if(i>=128){h.problem="压缩包条目过多";break;}
            if(name.contains('/')||name.contains('\\')||name.contains(':'))continue;
            if(name.endsWith(".hgt",Qt::CaseInsensitive)){
                if(!h.member.isEmpty()){h.problem="需要单瓦片 ZIP";break;}
                h.member=name;
            }else if(name.endsWith(".num",Qt::CaseInsensitive)||name.endsWith(".swb",Qt::CaseInsensitive))
                h.nearby<<name;
        }
        CSLDestroy(names);
        if(h.member.isEmpty())h.problem="ZIP 根目录无 HGT";
        else h.source=root+h.member;
        return h;
    }
    static qint64 size(const QString& path){
        VSIStatBufL info;
        return VSIStatL(path.toUtf8().constData(),&info)==0?info.st_size:-1;
    }
    QString sibling(const QString& name)const{return source.left(source.size()-member.size())+name;}
};

class HgtReader final:public ITerrainReader {
public:
    static bool archive(const QString& name){
        static const QRegularExpression re(R"(^(?:NASADEM_HGT_[NS]\d{2}[EW]\d{3}|[NS]\d{2}[EW]\d{3}(?:\.SRTMGL[13])?\.hgt)\.zip$)",QRegularExpression::CaseInsensitiveOption);
        return re.match(name).hasMatch();
    }
    bool accepts(const QFileInfo& f)const override{
        return f.suffix().toLower()=="hgt"||archive(f.fileName());
    }
    Identification identify(const QFileInfo& f,const Metadata& m)const override{
        Identification r;
        r.reader="HGT";r.format="HGT";
        const auto h=HgtFiles::locate(f.absoluteFilePath());
        if(!h.problem.isEmpty()){r.errors<<h.problem;return r;}
        if(h.zipped)r.format="HGT ZIP";
        static const QRegularExpression tileName(R"(^([NS])([0-9]{2})([EW])([0-9]{3})(?:\.(SRTMGL[13]))?\.HGT$)");
        auto match=tileName.match(h.member.toUpper());
        if(!match.hasMatch()){r.errors<<"HGT 瓦片命名";return r;}
        r.tile=h.member.left(7).toUpper();
        int south=match.captured(2).toInt()*(match.captured(1)=="S"?-1:1);
        int west=match.captured(4).toInt()*(match.captured(3)=="W"?-1:1);
        auto check=[&](bool ok,QString name){(ok?r.passed:r.errors)<<name;};
        check(south>=-90&&south<90&&west>=-180&&west<180&&!r.tile.startsWith("S00")&&!r.tile.endsWith("W000"),"瓦片编号");
        const auto folder=h.container.toUpper();
        QString code=match.captured(5);
        for(const auto& candidate:QStringList{"SRTMGL1","SRTMGL3","NASADEM_HGT"}){
            const bool nasa=candidate=="NASADEM_HGT";
            const auto full=nasa?candidate+"_"+r.tile:r.tile+"."+candidate+".HGT";
            if(folder==r.tile+"."+candidate || folder==full || folder==candidate || folder==candidate+(nasa?".001":".003")){
                check(code.isEmpty()||code==candidate,"产品标识一致");
                code=candidate;
                r.passed<<(h.zipped?"压缩包命名":"产品目录命名");
            }
        }
        if(!match.captured(5).isEmpty())r.passed<<"文件产品标识";
        if(h.zipped || folder.startsWith("NASADEM_HGT_") || folder.contains(".SRTMGL"))
            check(folder==r.tile+"."+code||folder==r.tile+".HGT"||folder==r.tile+"."+code+".HGT"||folder=="NASADEM_HGT_"+r.tile,"包名与瓦片一致");
        int n=m.w;
        check((n==1201||n==3601)&&m.h==n&&HgtFiles::size(h.source)==2LL*n*n,"行列与字节数");
        check(m.type=="Int16"&&m.hasNoData&&m.noData==-32768&&m.scale==1&&m.offset==0,"Int16 / -32768");
        check(m.pixelConvention=="Point"&&m.crs.endsWith("EPSG 4326"),"WGS84 点采样");
        const double step=1./(n-1);
        auto a=m.gt;
        check(std::abs(a[0]+step*.5-west)<1e-8&&std::abs(a[3]-step*.5-south-1)<1e-8&&
            std::abs(a[1]-step)<1e-11&&std::abs(a[5]+step)<1e-11&&a[2]==0&&a[4]==0,"共享边界与间距");
        check(m.unit.isEmpty()||QStringList{"m","metre","meter","meters","metres"}.contains(m.unit.toLower()),"高程单位");
        if(!m.vertical.isEmpty()||!m.verticalCode.isEmpty())check(m.verticalCode=="5773","垂直基准");
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(static_cast<GDALDataset*>(
            GDALOpen(h.source.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        check(ds && QByteArray(ds->GetDriverName())=="SRTMHGT","GDAL HGT 大端读取");
        for(const auto& name:h.nearby){
            const auto upper=name.toUpper();
            if(upper!=r.tile+".NUM"&&upper!=r.tile+".SWB")continue;
            r.assets<<name;
            if(code=="NASADEM_HGT")check(HgtFiles::size(h.sibling(name))==1LL*n*n,name+" 长度");
        }
        if(!code.isEmpty()){
            check(south>=-56&&south<60,"SRTM 纬度范围");
            check(n==(code=="SRTMGL3"?1201:3601),"产品分辨率");
            const bool nasa=code=="NASADEM_HGT";
            r.spec={{"name",nasa?QString("NASADEM HGT"):code},{"spacingCode",code},
                {"provider","NASA / LP DAAC"},{"surface","DEM"},{"horizontalEPSG",4326},
                {"latitudeArcSeconds",n==1201?3:1},{"heightType","orthometric"},{"unit","m"},
                {"model","EGM96"},{"verticalEPSG",5773},{"ruleVersion","6.6.2.4"},
                {"reference",nasa?QString("https://doi.org/10.5067/MEaSUREs/NASADEM/NASADEM_HGT.001"):
                 "https://doi.org/10.5067/MEaSUREs/SRTM/"+code+".003"}};
        }else{
            if(r.errors.isEmpty() && south>=-56 && south<60){
                if(n==3601)r.compatible<<"SRTMGL1"<<"NASADEM_HGT";
                else r.compatible<<"SRTMGL3";
                auto dir=f.absoluteDir();
                for(int level=0;level<5;++level){
                    const auto name=dir.dirName().toUpper();
                    QString hint;
                    if(name=="SRTM1"||name=="SRTMGL1")hint="SRTMGL1";
                    if(name=="SRTM3"||name=="SRTMGL3")hint="SRTMGL3";
                    if(name=="NASADEM"||name=="NASADEM_HGT")hint="NASADEM_HGT";
                    if(!hint.isEmpty())r.hints<<name+" → "+hint+(r.compatible.contains(hint)?"（候选）":"（分辨率不符）");
                    if(!dir.cdUp())break;
                }
            }
            r.spec={{"name","通用 HGT"},{"spacingCode","HGT"},{"surface","DEM"},
                    {"latitudeArcSeconds",n==1201?3:1},{"horizontalEPSG",4326}};
        }
        return r;
    }
};
}
