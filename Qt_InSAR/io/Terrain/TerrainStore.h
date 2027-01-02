#pragma once
#include "io/Terrain/TerrainReaderFactory.h"
#include "domain/terrain/TerrainProduct.h"
#include "algorithms/Terrain/TerrainGrid.h"
#include <QJsonDocument>
#include <QSaveFile>
#include <QDir>
#include <stdexcept>

namespace terrain {
class TerrainStore {
    static void require(bool ok,const QString& reason){
        if(!ok)throw std::runtime_error(reason.toUtf8().constData());
    }
    static QString hash(const QString& path){
        QFile file(path);
        QCryptographicHash h(QCryptographicHash::Sha256);
        require(QFileInfo(path).isFile() && file.open(QIODevice::ReadOnly) && h.addData(&file)
                && file.error()==QFile::NoError,"无法校验文件 "+path);
        return QString::fromLatin1(h.result().toHex());
    }
    static QString resolve(const QDir& dir,const QString& value){
        require(!value.isEmpty() && !value.contains(QChar::Null),"缺少引用路径");
        return QDir::cleanPath(dir.absoluteFilePath(value));
    }
    static QString maskHash(const QString& path){
        QString mask=path+".msk";
        return QFileInfo::exists(mask)?hash(mask):QString();
    }
    static void validateDisplay(const QJsonObject& o){
        const double lo=o["lower"].toDouble(),hi=o["upper"].toDouble();
        require(o["version"]==1 && o["palette"].toInt(-1)>=0 && o["palette"].toInt(-1)<=2
            && o["stretch"].toInt(-1)>=0 && o["stretch"].toInt(-1)<=2
            && o["lower"].isDouble() && o["upper"].isDouble() && lo<hi && std::isfinite(hi-lo)
            && o["constant"].isBool(),"地形显示参数无效，请核实清单");
    }
    static void validate(const TerrainProfile& p){
        require(QStringList{"DEM","DSM","DTM"}.contains(p.kind),"产品类型无效");
        require(p.datum=="unknown"||p.datum=="ellipsoid"||p.needsGrid(),"未知基准代码");
        require(p.metres==1 || p.metres==.3048 || std::abs(p.metres-1200./3937.)<1e-14,"高程单位无效");
    }
public:
    static TerrainProduct inspect(const QString& file,const TerrainProfile& profile){
        validate(profile);
        TerrainProduct p;
        p.path=QFileInfo(file).canonicalFilePath();
        require(!isTerrainQuality(p.path),"辅助质量栅格不能作为主高程");
        p.identity=TerrainProfile::key(p.path);
        p.profile=profile;
        Raster input;
        require(!p.path.isEmpty() && input.open(p.path),"无法读取单波段地形或空间参考 "+file);
        const auto& m=input.m;
        p.profile.gridBlocked|=m.evidence.protectedHeight();
        require(m.evidence.allows(profile)&&(!p.profile.gridBlocked||profile.datum=="unknown"||p.profile.ready()),"高程历史冲突或可能重复改正，请以仅显示方式重新导入");
        const auto identity=TerrainReaderFactory::identify(p.path,m);
        require(profile.userProduct.isEmpty() || identity.compatible.contains(profile.userProduct),"用户指定产品与当前栅格不兼容");
        p.decision=VerticalDecision::resolve(m,identity);
        p.identification=identity.json(profile.userProduct);
        p.grid.width=m.w;p.grid.height=m.h;p.grid.registration=m.pixelConvention;
        std::copy_n(m.gt,6,p.grid.affine.begin());
        std::unique_ptr<GDALDataset,decltype(&GDALClose)> ds(
            static_cast<GDALDataset*>(GDALOpen(p.path.toUtf8().constData(),GA_ReadOnly)),GDALClose);
        require(ds && ds->GetSpatialRef() && ds->GetRasterCount()==1,"缺少空间参考");
        auto sr=ds->GetSpatialRef();
        char* raw=nullptr;
        const char* options[]={"FORMAT=WKT2_2019",nullptr};
        require(sr->exportToWkt(&raw,options)==OGRERR_NONE && raw,"无法导出 WKT2");
        p.reference={QString::fromUtf8(raw),m.crs,m.xyUnit,m.vertical,m.verticalCode,sr->GetCoordinateEpoch()};
        CPLFree(raw);
        p.quality={ds->GetRasterBand(1)->GetMaskFlags(),m.hasNoData};
        p.band={{"index",1},{"role","elevation"},{"type",m.type},{"unit",m.unit},{"scale",m.scale},{"offset",m.offset}};
        if(m.hasNoData)p.band["noData"]=m.json().value("noData");
        return p;
    }

    // A reference manifest only. No conversion or source file edits.
    static TerrainProduct save(const QString& target,const QString& file,const TerrainProfile& profile,
                               const TerrainProduct* previous=nullptr,const QJsonObject& display={}){
        QFileInfo out(target);
        require(out.fileName().compare("terrain.qsar",Qt::CaseInsensitive)==0,"文件名必须为 terrain.qsar");
        require(!out.isSymLink() && !out.exists(),"目标已存在。请选择新的空目录以保留已有产品");
        auto p=inspect(file,profile);
        p.manifest=out.absoluteFilePath();
        p.digest=hash(p.path);
        p.maskDigest=maskHash(p.path);
        if(previous){
            require(previous->maskDigest==p.maskDigest,"外置掩膜已变化，请重新导入");
            if(previous->identification["reader"]=="ASF")
                require(p.identification==previous->identification,"ASF 转换记录已变化，请重新导入");
            require(previous->digest==p.digest && previous->grid.json()==p.grid.json(),"高程文件已变化，请重新导入");
            p.id=previous->id;p.history=previous->history;
        }
        auto settings=p.profile.json();
        settings["correctionGrid"]="";
        if(profile.needsGrid()&&!profile.grid.isEmpty()){
            require(QFileInfo(profile.grid)!=QFileInfo(file),"不能以高程文件作为改正格网");
            p.gridDigest=hash(profile.grid);
            settings["correctionGrid"]=out.dir().relativeFilePath(QFileInfo(profile.grid).absoluteFilePath());
        }
        require(p.decision.accepts(p.profile),"交付基准与保存设置冲突");
        for(const auto& e:GeoidCatalog::entries())
            if(p.gridDigest==QString::fromLatin1(e.digest))
                require(e.model==profile.datum&&!GeoidCatalog::external(profile.grid),"参考格网与基准不匹配或存在外置文件");
        p.record(previous?"saveAs":"importProfile");
        QJsonObject o{{"productType","Terrain"},{"schemaVersion",1},{"id",p.id},
            {"raster",out.dir().relativeFilePath(p.path)},{"sha256",p.digest},{"gridSha256",p.gridDigest},
            {"verticalDecision",p.decision.record(p.profile,p.gridDigest)},
            {"verticalContext",VerticalReference::context(p.profile)},
            {"horizontalContext",QJsonObject{{"role","product"},{"version",1},{"reference",p.reference.json()}}},
            {"spatialReference",p.reference.json()},{"grid",p.grid.json()},{"quality",p.quality.json()},
            {"identification",p.identification},{"band",p.band},{"sourceVerticalReference",TerrainProduct::declaredDatum(p.reference)},
            {"currentVerticalReference",profile.datum},{"profile",settings},{"history",p.history}};
        o["maskSha256"]=p.maskDigest;
        p.display=display.isEmpty()&&previous?previous->display:display;
        if(!p.display.isEmpty()){
            validateDisplay(p.display);
            o["display"]=p.display;
        }
        auto bytes=QJsonDocument(o).toJson();
        require(bytes.size()<=4194304,"清单过大");
        QSaveFile f(target);
        require(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),"保存失败 "+target);
        return p;
    }

    static TerrainProduct read(const QString& file){
        QFile f(file);
        require(f.open(QIODevice::ReadOnly)&&f.size()<=4194304,"清单不可读或超过 4 MiB");
        auto o=QJsonDocument::fromJson(f.readAll()).object();
        require(o["productType"]=="Terrain" && o["schemaVersion"].toDouble()==1 &&
                !QUuid(o["id"].toString()).isNull() && !o["history"].toArray().isEmpty(),"地形清单无效或版本不支持");
        for(const auto& entry:o["history"].toArray()){
            const auto event=entry.toObject();
            require(!event["event"].toString().isEmpty() && !event["software"].toString().isEmpty() &&
                    QDateTime::fromString(event["utc"].toString(),Qt::ISODateWithMs).isValid() &&
                    event["settings"].isObject(),"处理历史不完整");
        }
        if(o.contains("display"))validateDisplay(o["display"].toObject());
        auto dir=QFileInfo(file).dir();
        auto path=resolve(dir,o["raster"].toString());
        auto digest=hash(path);
        require(digest==o["sha256"].toString(),"高程文件内容已改变，停止恢复");
        auto s=o["profile"].toObject();
        TerrainProfile q;
        q.kind=s["kind"].toString();q.datum=s["verticalDatum"].toString();
        q.gridBlocked=s.value("gridBlocked").toBool();
        q.userProduct=s.value("userProduct").toString();
        q.source=s["source"].toString();q.metres=s["metresPerUnit"].toDouble();
        validate(q);
        require(s["source"].isString() && s["correctionGrid"].isString()
            && (!s.contains("gridBlocked")||s["gridBlocked"].isBool())
            && (!s.contains("userProduct")||s["userProduct"].isString())
            && s["conversion"]==q.json()["conversion"],"清单的高程设置字段不一致");
        if(q.metres!=1&&q.metres!=.3048)q.metres=1200./3937.;
        if(o.contains("verticalContext"))
            require(o["verticalContext"].toObject()==VerticalReference::context(q),"垂直转换记录与高程设置不一致");
        auto clean=s;
        clean.remove("correctionGrid");
        const auto last=o["history"].toArray().last().toObject();
        require(last["settings"].toObject()==clean && last["gridSha256"]==o["gridSha256"],"清单配置与最近历史不一致");
        auto p=inspect(path,q);
        p.maskDigest=maskHash(p.path);
        if(o.contains("maskSha256"))require(o["maskSha256"].isString() && o["maskSha256"].toString()==p.maskDigest,
            "外置掩膜已变化，停止恢复");
        p.display=o["display"].toObject();
        auto oldId=o["identification"].toObject();
        if(o.contains("maskSha256")){
            require(oldId["reader"]==p.identification["reader"] && oldId.value("userProduct").toString()==p.identification.value("userProduct").toString(),
                "产品身份已变化，请重新导入");
        }
        if(oldId["reader"]=="ASF"){
            auto oldEv=oldId["specification"].toObject()["heightEvidence"].toObject();
            if(oldEv.contains("parser"))require(p.identification==oldId,"ASF 元数据或转换历史已变化，请重新核实");
            else{
                auto now=p.identification["specification"].toObject()["heightEvidence"].toObject();
                auto hashes=now["sidecarSha256"].toObject();
                for(auto key:hashes.keys())if(key.endsWith(".log"))hashes.remove(key);
                require(now["family"]==oldEv["family"]&&hashes==oldEv["sidecarSha256"].toObject(),"旧版 ASF 配套文件不一致");
            }
        }
        require(o["grid"].toObject()==p.grid.json() && o["band"].toObject()==p.band &&
                o["quality"].toObject()==p.quality.json() && o["currentVerticalReference"]==q.datum &&
                o["sourceVerticalReference"]==TerrainProduct::declaredDatum(p.reference),"栅格或基准信息不一致");
        OGRSpatialReference a,b;
        auto saved=o["spatialReference"].toObject();
        if(o.contains("horizontalContext")){
            auto h=o["horizontalContext"].toObject();
            require(h["version"]==1&&h["role"]=="product"&&h["reference"].toObject()==saved,"空间参考角色或内容不一致");
        }
        require(a.importFromWkt(saved["wkt2"].toString().toUtf8().constData())==OGRERR_NONE &&
                b.importFromWkt(p.reference.nativeWkt.toUtf8().constData())==OGRERR_NONE &&
                a.IsSame(&b) && saved["coordinateEpoch"].toDouble()==p.reference.epoch,"空间参考已变化");
        p.id=o["id"].toString();p.history=o["history"].toArray();p.digest=digest;
        p.manifest=QFileInfo(file).absoluteFilePath();
        p.gridDigest=o["gridSha256"].toString();
        auto grid=s["correctionGrid"].toString();
        if(!grid.isEmpty()){
            p.profile.grid=resolve(dir,grid);
            require(q.needsGrid() && QFileInfo(p.profile.grid)!=QFileInfo(path) &&
                    hash(p.profile.grid)==p.gridDigest,"改正格网文件不匹配");
        }else require(p.gridDigest.isEmpty(),"缺少格网路径");
        if(o.contains("verticalDecision")){
            require(p.decision.accepts(p.profile)&&o["verticalDecision"].toObject()==p.decision.record(p.profile,p.gridDigest),
                "高程判定依据或格网来源已变化，请重新核验");
        }
        return p;
    }
};
}
