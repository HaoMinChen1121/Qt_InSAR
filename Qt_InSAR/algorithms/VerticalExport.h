#include "../domain/ProductDirectory.h"
#pragma once
#include "dataaccess/terrain/TerrainStore.h"
#include <QTemporaryDir>
#include <QDateTime>
#include <atomic>
#include <limits>

namespace terrain {
struct ExportOptions {
    QString path,parent,target="ellipsoid",targetGrid;
    TerrainProfile input;
    bool cog=false,fp64=false;
};
struct ExportResult {
    QString file,error;
    TerrainProfile output;
    QJsonObject quality;
};
struct ExportProgress {
    std::atomic_bool cancel{false};
    std::atomic_int percent{0};
    static int CPL_STDCALL copy(double portion,const char*,void* data){
        auto p=static_cast<ExportProgress*>(data);
        p->percent=80+int(15*portion);
        return !p->cancel.load();
    }
};
inline ExportResult exportHeight(const ExportOptions& o,ExportProgress& progress){
    ExportResult result;
    try {
        auto check=[&](bool ok,QString error){
            if(progress.cancel.load())throw std::runtime_error("已取消转换");
            if(!ok)throw std::runtime_error(error.toUtf8().constData());
        };
        Raster src,model;
        check(src.open(o.path),"无法读取源地形");
        auto horizontal=src.horizontal();
        OGRSpatialReference wgs;
        check(wgs.importFromEPSG(4326)==OGRERR_NONE&&horizontal.IsSameGeogCS(&wgs),"仅支持 WGS 84 水平基准");
        TerrainGrid input;
        bool ready=input.open(o.path,o.input,&horizontal);
        check(ready,input.issue.isEmpty()?QStringLiteral("请先核验输入基准、单位及格网"):input.issue);
        auto& p=result.output;
        p.datum=o.target;p.kind=o.input.kind;p.source="InSAR vertical export · "+QFileInfo(o.path).fileName();
        p.gridBlocked=o.target=="ellipsoid";
        OGRSpatialReference output=horizontal;
        QString targetHash;
        if(p.gridBlocked&&horizontal.IsGeographic())
            check(output.importFromEPSG(4979)==OGRERR_NONE,"无法创建三维 WGS 84 坐标系");
        if(!p.gridBlocked){
            check(o.target=="EGM96"||o.target=="EGM2008","不支持的输出基准");
            p.grid=o.targetGrid.isEmpty()?GeoidCatalog::match(o.target,false):o.targetGrid;
            auto entry=GeoidCatalog::identify(p.grid);
            check(entry&&entry->model==o.target&&!GeoidCatalog::external(p.grid)&&model.open(p.grid,&horizontal),"缺少已核验的目标模型格网，请检查资源库");
            targetHash=QString::fromLatin1(entry->digest);
            model.cyclic=model.horizontal().IsGeographic()&&std::abs(model.m.gt[1]*model.m.w-360.)<1e-6;
            OGRSpatialReference vertical;
            check(vertical.importFromEPSG(o.target=="EGM96"?5773:3855)==OGRERR_NONE&&
                output.SetCompoundCS(("WGS 84 horizontal + "+o.target+" height").toUtf8().constData(),&horizontal,&vertical)==OGRERR_NONE,"无法创建复合坐标系");
        }
        check(!o.parent.isEmpty()&&QDir(o.parent).exists(),"输出目录不存在");
        productdir::Run dir(o.parent,"DEM","01_CONVERT",o.path,{},o.target);
        check(dir.isValid(),"无法建立成果目录");
        auto file=dir.filePath("height_"+o.target+".tif");
        auto tmp=o.cog?dir.filePath("working.tif"):file;
        auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
        check(driver!=nullptr,"缺少 GeoTIFF 驱动");
        using Dataset=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
        auto& m=src.m;
        CPLStringList opts;
        opts.AddString("TILED=YES");opts.AddString("COMPRESS=DEFLATE");opts.AddString("BIGTIFF=IF_SAFER");
        Dataset ds(driver->Create(tmp.toUtf8().constData(),m.w,m.h,1,o.fp64?GDT_Float64:GDT_Float32,opts.List()),GDALClose);
        check(ds&&ds->SetGeoTransform(m.gt)==CE_None&&ds->SetSpatialRef(&output)==CE_None,"无法写入输出空间参考");
        auto b=ds->GetRasterBand(1);
        double nan=std::numeric_limits<double>::quiet_NaN();
        check(b->SetUnitType("m")==CE_None&&b->SetNoDataValue(nan)==CE_None&&
              ds->SetMetadataItem("VERTICAL_DATUM",o.target.toUtf8().constData())==CE_None&&
              ds->SetMetadataItem("AREA_OR_POINT",m.pixelConvention=="Point"?"Point":"Area")==CE_None,"写入高程声明失败");
        ds->SetMetadataItem("SOURCE_HEIGHT_REFERENCE",o.input.datum.toUtf8().constData());
        std::vector<double> row(m.w);
        double low=1e30,high=-1e30,sum=0,maxRound=0;
        qint64 count=0;
        // Hash normalized values, including the invalid pixel locations, across both drivers.
        QCryptographicHash written(QCryptographicHash::Sha256),reopened(QCryptographicHash::Sha256);
        auto digestRow=[&](QCryptographicHash& hash){
            for(auto& v:row)if(std::isnan(v))v=nan;
            hash.addData(reinterpret_cast<const char*>(row.data()),int(row.size()*sizeof(double)));
        };
        for(int j=0;j<m.h;++j){
            check(true,{});
            for(int i=0;i<m.w;++i){
                double x=0,y=0,h=0,n=0,z=0,original=0;
                GDALApplyGeoTransform(m.gt,i+.5,j+.5,&x,&y);
                row[i]=nan;
                if(!input.mapPair(i,j,x,y,original,h))continue;
                if(p.needsGrid())check(model.sample(true,x,y,0,n),"目标格网采样失败");
                check(VerticalReference::convert(p,h,n,z,true),"目标高程转换失败");
                if(o.input.datum==p.datum&&(!p.needsGrid()||QFileInfo(p.grid)==QFileInfo(o.input.grid)))z=original;
                row[i]=o.fp64?z:double(float(z));
                maxRound=std::max(maxRound,std::abs(row[i]-z));
                low=std::min(low,row[i]);high=std::max(high,row[i]);sum+=row[i];++count;
            }
            check(!input.failed()&&b->RasterIO(GF_Write,0,j,m.w,1,row.data(),m.w,1,GDT_Float64,0,0)==CE_None,"高程读写失败");
            digestRow(written);
            progress.percent=int(80LL*(j+1)/m.h);
        }
        auto report=input.report();
        check(count>0&&!report["missingCorrection"].toDouble()&&!report["invalidHeight"].toDouble(),"存在未覆盖的改正格网、无效高程或无有效输出，请先执行高程质量检查");
        CPLErrorReset();ds.reset();check(CPLGetLastErrorType()<CE_Failure,"写入失败，请检查磁盘空间");
        if(o.cog){
            auto cog=GetGDALDriverManager()->GetDriverByName("COG");
            ds.reset(static_cast<GDALDataset*>(GDALOpen(tmp.toUtf8().constData(),GA_ReadOnly)));
            check(cog&&ds,"COG 驱动或中间文件不可用");
            CPLStringList options;options.AddString("COMPRESS=DEFLATE");options.AddString("BIGTIFF=IF_SAFER");
            Dataset copy(cog->CreateCopy(file.toUtf8().constData(),ds.get(),FALSE,options.List(),ExportProgress::copy,&progress),GDALClose);
            check(bool(copy),"生成 COG 失败");copy.reset();ds.reset();
            check(QFile::remove(tmp),"清理中间文件失败");
        }
        Raster verify;
        check(verify.open(file)&&verify.m.w==m.w&&verify.m.h==m.h&&horizontal.IsSame(&verify.horizontal())&&
              verify.m.evidence.allows(p)&&verify.m.unit=="m","成果空间参考或高程声明复核失败");
        for(int k=0;k<6;++k)check(std::abs(verify.m.gt[k]-m.gt[k])<1e-8,"输出格网发生变化");
        ds.reset(static_cast<GDALDataset*>(GDALOpen(file.toUtf8().constData(),GA_ReadOnly)));
        check(bool(ds),"无法复读输出文件");
        if(o.cog)check(QByteArray(ds->GetMetadataItem("LAYOUT","IMAGE_STRUCTURE"))=="COG","COG 布局不正确");
        for(int j=0;j<m.h;++j){
            check(ds->GetRasterBand(1)->RasterIO(GF_Read,0,j,m.w,1,row.data(),m.w,1,GDT_Float64,0,0)==CE_None,"复读输出像元失败");
            digestRow(reopened);
            progress.percent=95+int(4LL*(j+1)/m.h);
        }
        ds.reset();
        check(written.result()==reopened.result(),"写入后像元或无效掩膜不一致");
        TerrainGrid roundtrip;
        check(roundtrip.open(file,p,&horizontal),"成果无法作为处理地形重新读取");
        auto manifest=dir.filePath("terrain.qsar");
        auto product=TerrainStore::save(manifest,file,p);
        TerrainStore::read(manifest);
        result.quality={{"valid",double(count)},{"noData",double(m.w)*m.h-count},{"minM",low},{"maxM",high},
            {"readbackVerified",true},{"meanM",sum/count},{"maxRoundingM",maxRound},{"sourceAudit",report}};
        QJsonObject history{{"source",o.path},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
            {"input",o.input.json()},{"output",p.json()},{"targetGridSHA256",targetHash},{"outputSHA256",product.digest},
            {"format",o.cog?"COG":"GTiff"},{"type",verify.m.type},{"formula","h = source_m + N_source; target_m = h - N_target"}};
        auto write=[&](QString name,QByteArray bytes){
            QSaveFile f(dir.filePath(name));
            check(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),"写入质检或转换记录失败");
        };
        write("vertical_quality.json",QJsonDocument(result.quality).toJson());
        write("conversion_history.json",QJsonDocument(history).toJson());
        write("conversion.log",QString("%1 → %2 (m)  %3 × %4  有效 %5\n%6\n").arg(o.input.datum,p.datum).arg(m.w).arg(m.h).arg(count).arg(file).toUtf8());
        dir.setAutoRemove(false);result.file=file;progress.percent=100;
    }catch(const std::exception& e){result.error=QString::fromUtf8(e.what());}
    return result;
}
}
