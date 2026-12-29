#pragma once
#include "GrdLut.h"
#include <gdal_priv.h>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
#include <array>
#include <atomic>
#include "domain/Version.h"
namespace grd {
struct Job {
    QString source,folder;
    QStringList polarizations,keys;
    bool thermal=true,db=false;
    int edgeDN=0;
};
struct Progress {std::atomic<int> percent{0};std::atomic<bool> cancel{false};};
struct Stats {
    qint64 count=0;
    double lo=0,hi=0,mean=0,m2=0;
    std::array<qint64,1202> bins{};
    void push(double v,double db){
        if(!count)lo=hi=v;
        lo=std::min(lo,v);hi=std::max(hi,v);
        double d=v-mean;mean+=d/++count;m2+=d*(v-mean);
        ++bins[qBound(0,int(std::floor((db+90)*10))+1,1201)];
    }
    double percentile(double p)const{
        qint64 n=0;
        for(int i=0;i<1202;++i)if((n+=bins[i])>=p*count)return -90+(i-1)*.1;
        return 30;
    }
    QJsonObject json()const{
        QJsonArray a;for(auto v:bins)a.append(double(v));
        return {{"valid",double(count)},{"min",lo},{"max",hi},{"mean",mean},{"stddev",count?std::sqrt(m2/count):0},
            {"dbP02Approx",percentile(.02)},{"dbP98Approx",percentile(.98)},{"dbHistogram",a}};
    }
};
using Dataset=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
inline void save(QString f,QJsonObject data){
    QSaveFile file(f);auto raw=QJsonDocument(data).toJson();
    require(file.open(QIODevice::WriteOnly)&&file.write(raw)==raw.size()&&file.commit(),"写入失败 "+f);
}
inline void io(GDALRasterBand* band,int y,void* buf,GDALDataType type,bool write=true){
    int w=band->GetXSize();
    if(band->RasterIO(write?GF_Write:GF_Read,0,y,w,1,buf,w,1,type,0,0)!=CE_None)
        throw std::runtime_error("读取或写入栅格行失败，请检查文件和剩余空间");
}
inline Dataset create(QString dest,GDALDataset* src,bool mask){
    auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
    require(driver,"GDAL 缺少 GTiff");
    CPLStringList options;options.AddString("BIGTIFF=IF_SAFER");options.AddString("COMPRESS=DEFLATE");
    Dataset ds(driver->Create(dest.toUtf8(),src->GetRasterXSize(),src->GetRasterYSize(),1,mask?GDT_Byte:GDT_Float32,options.List()),GDALClose);
    require(bool(ds),"无法创建 "+dest);
    if(src->GetGCPCount())require(ds->SetGCPs(src->GetGCPCount(),src->GetGCPs(),src->GetGCPSpatialRef())==CE_None,"GCP 写入失败");
    else{
        double gt[6];
        if(src->GetGeoTransform(gt)==CE_None)require(ds->SetGeoTransform(gt)==CE_None&&ds->SetProjection(src->GetProjectionRef())==CE_None,"空间参考写入失败");
    }
    require(ds->GetRasterBand(1)->SetNoDataValue(mask?0:-9999)==CE_None,"NoData 写入失败");
    return ds;
}
struct Output {
    QString key,file;
    bool db;
    Dataset ds;
    Stats stats;
    Stats logStats;
};
inline QString process(const Job& job,Progress& progress){
    require(!job.folder.isEmpty()&&job.edgeDN>=0&&job.edgeDN<=65535,"输出目录或阈值无效");
    require(!job.keys.isEmpty()&&!job.polarizations.isEmpty()&&QDir(job.folder).exists(),"请选择输出目录、极化及系数");
    for(auto k:job.keys)require(QStringList{"sigmaNought","betaNought","gamma"}.contains(k),"不支持的定标系数");
    require(QSet<QString>(job.keys.begin(),job.keys.end()).size()==job.keys.size(),"输出类型重复");
    auto inv=s1meta::Inventory::read(job.source);
    require(inv.error.isEmpty(),inv.error);
    QTemporaryDir tmp(QDir(job.folder).absoluteFilePath(".grd-XXXXXX"));
    require(tmp.isValid(),"无法创建工作目录");
    QJsonArray bands,reports;
    int done=0;
    QSet<QString> seen;
    for(auto pol:job.polarizations){
        require(QStringList{"VV","VH","HH","HV"}.contains(pol)&&!seen.contains(pol),"极化无效或重复");seen.insert(pol);
        QJsonObject row;
        for(auto v:inv.bands){
            auto r=v.toObject();
            if(r["key"].toString().section('/',1,1)!=pol)continue;
            require(row.isEmpty()&&r["type"]=="GRD"&&r["value"]=="Detected"&&r["projection"]=="Ground Range","仅支持单景标准 Sentinel-1 GRD，每极化一幅影像");
            row=r;
        }
        require(!row.isEmpty()&&row["calibration"]=="头信息匹配","极化或定标 XML 缺失、身份不符 "+pol);
        auto state=row["thermal"].toString().trimmed();
        bool corrected=state=="true"||state=="1";
        bool subtract=job.thermal&&!corrected;
        if(subtract)require((state=="false"||state=="0")&&row["noise"]=="头信息匹配","热噪声状态不明确或噪声 XML 不匹配");
        auto name=row["file"].toString();
        require(QRegularExpression("^s1[a-z0-9]+-[a-z0-9]+-grd-"+pol.toLower()+"-[a-z0-9-]+[.]xml$").match(name).hasMatch(),"不支持的 measurement 命名");
        auto measurement=inv.safeRoot+"/measurement/"+QFileInfo(name).completeBaseName()+".tiff";
        Dataset src(static_cast<GDALDataset*>(GDALOpen(measurement.toUtf8(),GA_ReadOnly)),GDALClose);
        require(src&&src->GetRasterCount()==1&&src->GetRasterBand(1)->GetRasterDataType()==GDT_UInt16,"缺少原始单波段 UInt16 measurement TIFF，元数据包不能定标");
        int w=src->GetRasterXSize(),h=src->GetRasterYSize();
        require(w==row["width"].toInt()&&h==row["height"].toInt(),"影像与注释尺寸不同");
        if(progress.cancel)throw std::runtime_error("任务已取消");
        Lut lut;lut.load(inv.safeRoot+"/annotation/calibration",name,w,subtract);
        QString prefix="S1_"+pol+"_";
        auto maskName=prefix+"valid_mask.tif";
        auto mask=create(tmp.filePath(maskName),src.get(),true);
        std::vector<Output> outputs;
        for(auto k:job.keys)for(int d=0;d<=(job.db?1:0);++d){
            QString file=prefix+(k=="gamma"?"gamma0":QString(k).replace("Nought","0"))+(d?"_db":"")+".tif";
            auto dataset=create(tmp.filePath(file),src.get(),false);
            dataset->GetRasterBand(1)->SetUnitType(d?"dB":"1");
            dataset->SetMetadataItem("BACKSCATTER",k.toUtf8());
            outputs.push_back({k,file,bool(d),std::move(dataset),{}});
        }
        std::vector<quint16> dn(w);std::vector<unsigned char> valid(w);
        std::vector<float> linear(w),db(w);Values noise(w,0),factor;
        const bool hasMask=!(src->GetRasterBand(1)->GetMaskFlags()&GMF_ALL_VALID);
        std::vector<unsigned char> inputMask(w,255);
        int hasNoData=0;auto nd=src->GetRasterBand(1)->GetNoDataValue(&hasNoData);
        qint64 rejected[5]={};
        for(int y=0;y<h;++y){
            if(progress.cancel)throw std::runtime_error("任务已取消");
            io(src->GetRasterBand(1),y,dn.data(),GDT_UInt16,false);
            if(hasMask)io(src->GetRasterBand(1)->GetMaskBand(),y,inputMask.data(),GDT_Byte,false);
            if(subtract)lut.noiseLine(y,noise);
            int l=0,r=w-1;
            if(job.edgeDN>0){
                while(l<w&&dn[l]<=job.edgeDN)++l;
                while(r>=l&&dn[r]<=job.edgeDN)--r;
            }
            for(int x=0;x<w;++x){
                int reason=(!inputMask[x]||!dn[x]||(hasNoData&&dn[x]==nd))?1:(x<l||x>r)?2:noise[x]<0?3:
                    double(dn[x])*dn[x]<=noise[x]?4:0;
                ++rejected[reason];valid[x]=reason?0:1;
            }
            io(mask->GetRasterBand(1),y,valid.data(),GDT_Byte);
            for(auto& o:outputs){
                if(!o.db){
                    lut.cal.constFind(o.key).value().line(y,factor);
                    for(int x=0;x<w;++x){
                        if(!valid[x]){linear[x]=db[x]=-9999;continue;}
                        double p=double(dn[x])*dn[x]-noise[x];
                        linear[x]=float(p/(factor[x]*factor[x]));
                        if(!(linear[x]>0&&std::isfinite(linear[x])))throw std::runtime_error("功率超出 Float32 范围");
                        db[x]=float(10*std::log10(double(linear[x])));
                    }
                }
                auto& values=o.db?db:linear;
                for(int x=0;x<w;++x)if(valid[x]){
                    o.stats.push(values[x],db[x]);
                    if(!o.db)o.logStats.push(db[x],db[x]);
                }
                io(o.ds->GetRasterBand(1),y,values.data(),GDT_Float32);
            }
            progress.percent=(done*h+y+1)*99LL/(job.polarizations.size()*h);
        }
        require(rejected[0]>0,"无有效像元，请检查输入和噪声配置");
        CPLErrorReset();mask.reset();
        for(auto& o:outputs){
            o.ds.reset();
            auto dbStats=o.db?o.stats.json():o.logStats.json();
            dbStats.remove("dbHistogram");
            bands.append(QJsonObject{{"file",o.file},{"polarization",pol},{"subSwath",row["key"].toString().section('/',0,0)},
                {"width",w},{"height",h},{"layerType",o.key+(o.db?" dB":" Linear")},{"defaultVisible",bands.isEmpty()},
                {"unit",o.db?"dB":"1"},{"stats",o.stats.json()},{"dbStats",dbStats},{"mask",maskName}});
        }
        require(CPLGetLastErrorType()<CE_Failure,"输出刷新失败");
        reports.append(QJsonObject{{"polarization",pol},{"annotation",name},{"inputThermal",state},{"subtracted",subtract},
            {"noiseModel",subtract?(lut.legacy?"range":"range*azimuth"):"none"},{"valid",double(rejected[0])},
            {"coverage",double(rejected[0])/w/h},{"zeroOrNoData",double(rejected[1])},{"edge",double(rejected[2])},
            {"noNoiseCoverage",double(rejected[3])},{"nonPositive",double(rejected[4])},{"gcps",src->GetGCPCount()}});
        ++done;
    }
    QJsonObject result{{"format","QSAR-1.0"},{"schemaVersion","2.0"},{"productType","GRDBackscatter"},
        {"created",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},{"softwareVersion",INSAR_VERSION},
        {"sourceMaster",QFileInfo(job.source).fileName()},{"sourcePath",job.source},{"ipf",inv.ipf},
        {"edgeThresholdDN",job.edgeDN},{"terrainCorrected",false},{"thermalRequested",job.thermal},
        {"histogramSpec","dB [-90,30), 0.1 dB bins plus underflow and overflow"},
        {"edgeMethod",job.edgeDN?"row-connected low DN (experimental)":"mask and zero only"},
        {"noiseOutsideBlocks","NoData"},{"azimuthEndpointPolicy","hold inside declared block"},
        {"reports",reports},{"bands",bands}};
    save(tmp.filePath("calibration_quality.json"),result);
    save(tmp.filePath("calibrated.qsar"),result);
    QString dir=QDir(job.folder).absoluteFilePath("S1_GRD_CAL_"+QUuid::createUuid().toString(QUuid::WithoutBraces).left(10));
    require(!progress.cancel,"任务已取消");
    require(QDir().rename(tmp.path(),dir),"无法提交输出目录");tmp.setAutoRemove(false);
    progress.percent=100;return dir+"/calibrated.qsar";
}
}
