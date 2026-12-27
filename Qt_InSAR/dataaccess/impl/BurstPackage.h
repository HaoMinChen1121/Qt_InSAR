#pragma once
#include "domain/BurstOverlap.h"
#include "BurstExtractor.h"
#include "BurstView.h"
#include "dataaccess/annotation/SlcAnnotationReader.h"
#include "domain/Stage.h"
#include <gdal_priv.h>
#include <QMap>
#include <QRegularExpression>
#include <QStorageInfo>
#include <memory>
#include <cmath>
#include <algorithm>
#include <limits>
#include <functional>
#include <cstring>

namespace burstpack {
using stage::ensure;
using DS=std::unique_ptr<GDALDataset,decltype(&GDALClose)>;
struct Band {
    QString swath,pol,rasterPath,date,orbitDirection,source,xml;
    QVector<BurstInfo> bursts;
    SarSensorInfo sensorInfo;
    QList<OrbitStateVector> orbitVectors;
    double steeringRate=0;
    SlcAnnotation ann;
};
inline Band single(QString file,QString xml){
    Band b;
    SlcAnnotationReader reader;
    ensure(reader.open(xml),"无法读取 annotation XML");
    b.ann=reader.readAll();
    const auto& a=b.ann;
    auto id=a.identity;
    b.swath=id.swath.toUpper();b.pol=id.polarization.toUpper();
    ensure(id.productType=="SLC"&&id.missionId.startsWith("S1")&&
        QRegularExpression("^IW[123]$").match(b.swath).hasMatch()&&
        QRegularExpression("^[VH]{2}$").match(b.pol).hasMatch(),"仅支持 Sentinel-1 IW SLC");
    auto name=QFileInfo(file).completeBaseName().toLower();
    if(name.startsWith("s1")&&name.contains("-slc-"))
        ensure(name==QFileInfo(xml).completeBaseName().toLower()&&name.startsWith((id.missionId+"-"+b.swath+"-slc-"+b.pol+"-").toLower()),"TIFF 与 XML 文件名或条带不一致");
    DS ds(static_cast<GDALDataset*>(GDALOpen(file.toUtf8(),GA_ReadOnly)),GDALClose);
    ensure(ds&&ds->GetRasterCount()==1,"需要单波段复数 TIFF");
    auto type=ds->GetRasterBand(1)->GetRasterDataType();
    ensure(type==GDT_CInt16||type==GDT_CFloat32,"需要 CInt16 或 CFloat32 复数影像");
    ensure(a.linesPerBurst>0&&a.samplesPerBurst==ds->GetRasterXSize()&&
        a.numberOfSamples==a.samplesPerBurst&&a.numberOfLines==ds->GetRasterYSize()&&
        qint64(a.linesPerBurst)*a.burstList.size()==a.numberOfLines,"XML 与影像尺寸或 Burst 数不匹配");
    b.source="single_tiff";b.xml=xml;b.rasterPath=file;b.steeringRate=a.azimuthSteeringRate;
    b.date=id.startTime.toString("yyyyMMdd");b.orbitDirection=id.passDirection;
    auto& s=b.sensorInfo;s.missionId=id.missionId;s.sensorType="Sentinel-1";s.acquisitionMode="IW";
    s.productType=SarProductType::SLC;s.acquisitionStart=id.startTime;s.acquisitionStop=id.stopTime;
    s.rangeSpacing=a.rangePixelSpacing;s.azimuthSpacing=a.azimuthPixelSpacing;s.nearRange=a.slantRangeTime*149896229.;
    s.rangeSamplingRate=a.rangeSamplingRate;s.prf=a.azimuthFrequency;s.centerFreq=a.radarFrequency;
    if(s.centerFreq>0)s.wavelength=299792458./s.centerFreq;
    for(auto& o:a.orbitList)b.orbitVectors.append(OrbitStateVector{o.utcTime,o.relativeTime,o.posX,o.posY,o.posZ,o.velX,o.velY,o.velZ,o.subMsUs});
    for(const auto& t:a.burstList){
        BurstInfo i;i.index=b.bursts.size();i.firstLine=i.index*a.linesPerBurst;i.lines=a.linesPerBurst;
        i.samples=a.samplesPerBurst;i.absoluteId=t.burstIdAbsolute;i.azimuthTime=t.azimuthTime;
        i.azimuthAnxTime=t.azimuthAnxTime;i.sensingTime=t.sensingTime;i.byteOffset=t.byteOffset;i.azimuthFrequency=s.prf;
        ensure(i.azimuthTime.isValid()&&(!i.index||i.azimuthTime>b.bursts.last().azimuthTime),"Burst 时间缺失或顺序错误");
        qint64 best=5000;
        for(const auto& dc:a.dopplerEstimates)if(dc.azimuthTime.isValid()&&qAbs(dc.azimuthTime.msecsTo(i.azimuthTime))<best){
            best=qAbs(dc.azimuthTime.msecsTo(i.azimuthTime));i.dataDcPoly=dc.dataDcPoly;i.dcT0=dc.t0;
        }
        best=std::numeric_limits<qint64>::max();
        for(const auto& fm:a.azimuthFmRates)if(fm.azimuthTime.isValid()&&!fm.polynomial.isEmpty()){
            auto delta=qAbs(fm.azimuthTime.msecsTo(i.azimuthTime));
            if(delta<best){best=delta;i.azimuthFmRate=fm.polynomial.first();}
        }
        b.bursts.append(i);
    }
    return b;
}
// Approximate coverage of stored rows using interpolated annotation grid edges.
inline QJsonArray ring(const Band& b,const BurstInfo& i){
    QMap<int,QMap<int,GeolocationPoint>> rows;
    for(auto p:b.ann.geolocationGrid)rows[p.line][p.pixel]=p;
    QJsonArray result;
    if(rows.size()<2||rows.firstKey()>i.firstLine||rows.lastKey()<i.firstLine+i.lines-1)return {};
    for(int line:{i.firstLine,i.firstLine+i.lines-1}){
        auto high=rows.lowerBound(line),low=high;
        if(high.key()!=line)--low;
        double t=low==high?0.:double(line-low.key())/(high.key()-low.key());
        auto keys=low.value().keys();if(keys.size()<2)return {};
        if(line!=i.firstLine)std::reverse(keys.begin(),keys.end());
        for(int x:keys){
            if(!high.value().contains(x))return {};
            auto a=low.value()[x],z=high.value()[x];
            if(std::abs(z.longitude-a.longitude)>180)return {};
            result.append(QJsonArray{a.longitude+t*(z.longitude-a.longitude),a.latitude+t*(z.latitude-a.latitude)});
        }
    }
    result.append(result.first());return result;
}
inline QJsonArray polygonCoordinates(const QJsonArray& exterior){
    QJsonArray rings;
    rings.append(QJsonValue(exterior));
    return rings;
}
inline void swathGeometry(SarSensorInfo& s,const SlcAnnotation& a){
    if(a.slantRangeTime>0&&a.rangePixelSpacing>0&&a.samplesPerBurst>0){
        s.nearRange=a.slantRangeTime*149896229.;
        s.rangeSpacing=a.rangePixelSpacing;
        s.farRange=s.nearRange+(a.samplesPerBurst-1)*s.rangeSpacing;
    }
    if(a.azimuthPixelSpacing>0)s.azimuthSpacing=a.azimuthPixelSpacing;
    if(a.incidenceAngleMidSwath>0)s.incidenceAngleMid=a.incidenceAngleMidSwath;
    if(a.azimuthFrequency>0)s.prf=a.azimuthFrequency;
}
inline QString publish(const Band& b,const QVector<int>& sel,QString source,QString dest,QString role,
                       std::function<bool()> stop,std::function<void(int)> progress,QString reference={}){
    auto safe=[](QString s){return QRegularExpression("^[a-zA-Z0-9_-]{1,48}$").match(s).hasMatch();};
    ensure(safe(role)&&safe(b.swath)&&safe(b.pol),"角色、条带或极化名称无效");
    ensure(!sel.isEmpty()&&QDir().mkpath(dest),"请选择 Burst 和可写目录");
    QTemporaryDir tmp(QDir(dest).filePath(".extract_XXXXXX"));ensure(tmp.isValid(),"无法创建临时目录");
    QDir dir(tmp.path());
    if(!b.xml.isEmpty())ensure(QFile::copy(b.xml,dir.filePath("annotation.xml")),"无法保存原始 XML");
    QJsonArray bands,items,features;
    auto sensor=b.sensorInfo;swathGeometry(sensor,b.ann);
    QDir other=QFileInfo(reference).dir();
    QJsonArray previous;
    if(!reference.isEmpty()){
        auto report=stage::read(other.filePath("burst_quality.json"));
        auto kind=report["sourceKind"].toString();
        ensure(((kind=="SAFE"&&b.source=="single_tiff")||(kind=="single_tiff"&&b.source=="SAFE"))&&
            report["swath"]==b.swath&&report["polarization"]==b.pol,"对照需选择另一来源的同条带同极化 burst.qsar");
        previous=report["bursts"].toArray();
    }
    int done=0,total=0,width=0;
    bool continuous=sel.size()>1;
    QJsonArray offsets,times;
    for(int index:sel){
        ensure(!stop(),"已取消");ensure(index>=0&&index<b.bursts.size(),"Burst 索引越界");
        auto i=b.bursts[index];BurstView view;
        ensure(view.open(b.rasterPath,i),"无法读取指定 Burst");
        int w=view.width(),h=view.height();
        ensure((!i.samples||i.samples==w)&&(view.sourceDataType()=="CInt16"||view.sourceDataType()=="CFloat32"),"复数格式或宽度不匹配");
        ensure(!width||width==w,"联合预览要求相同宽度");
        width=w;
        int overlap=0;
        if(done){
            auto prev=b.bursts.at(sel[done-1]);
            ensure(index>sel[done-1],"Burst 序号必须递增");
            auto tSub=[&](int j){return b.ann.burstList.value(j).subMsUs;};
            auto us=prev.azimuthTime.msecsTo(i.azimuthTime)*1000+tSub(index)-tSub(sel[done-1]);
            if(i.index!=prev.index+1||i.firstLine!=prev.firstLine+prev.lines||prev.lines!=h||
               !prev.azimuthTime.isValid()||!i.azimuthTime.isValid()||us<=0||!(b.ann.azimuthTimeInterval>0))continuous=false;
            else overlap=qBound(0,h-qRound(us/(1e6*b.ann.azimuthTimeInterval)),h);
        }
        offsets.append(total);times.append(i.azimuthTime.toString(Qt::ISODateWithMs));
        QStorageInfo storage(tmp.path());
        ensure(!storage.isValid()||storage.bytesAvailable()>qint64(w)*h*13+1048576,"磁盘空间不足");
        auto base=BurstExtractor::makeBaseName(role,b.swath,b.pol,i.index,b.date);
        BurstExtractor::Options opt;opt.sensorInfo=&sensor;opt.orbitVectors=&b.orbitVectors;
        opt.orbitDirection=b.orbitDirection;opt.source=b.source;opt.burstAbsoluteId=i.absoluteId;
        opt.azimuthSteeringRate=b.steeringRate;opt.cancelled=stop;
        ensure(BurstExtractor::extract(view,tmp.path(),base,opt),stop()?"已取消":"复数输出失败 "+base);
        auto tif=base+".tif",amp=base+"_amplitude.tif",mask=base+"_validity.tif";
        auto side=dir.filePath(base+".json");
        auto meta=stage::read(side);ensure(!meta.isEmpty(),"元数据写入失败");
        auto t=b.ann.burstList.value(index);
        bool exact=t.firstValidSample.size()==h&&t.lastValidSample.size()==h;
        ensure(exact||b.source=="registered_qsar","注释缺少逐行有效采样范围");
        DS check(static_cast<GDALDataset*>(GDALOpen(dir.filePath(tif).toUtf8(),GA_ReadOnly)),GDALClose);
        ensure(check&&check->GetRasterXSize()==w&&check->GetRasterYSize()==h,"输出尺寸错误");
        auto driver=GetGDALDriverManager()->GetDriverByName("GTiff");
        DS intensity(driver->Create(dir.filePath(amp).toUtf8(),w,h,1,GDT_Float32,nullptr),GDALClose);
        DS valid(driver->Create(dir.filePath(mask).toUtf8(),w,h,1,GDT_Byte,nullptr),GDALClose);
        ensure(intensity&&valid,"辅助波段创建失败");
        intensity->GetRasterBand(1)->SetNoDataValue(NAN);
        DS refIQ(nullptr,GDALClose),refMask(nullptr,GDALClose);
        if(!reference.isEmpty()){
            QString stem;
            for(auto entry:previous){
                auto obj=entry.toObject();
                if(obj["burstNumber"].toInt()==i.index+1&&obj["firstLine0"].toInt(-1)==i.firstLine&&
                   obj["azimuthSubMsUs"].toInt()==t.subMsUs)stem=obj["name"].toString();
            }
            ensure(QRegularExpression("^[a-zA-Z0-9_-]+$").match(stem).hasMatch(),"缺少对应 Burst");
            auto old=stage::read(other.filePath(stem+".json"))["burst"].toObject();
            auto current=meta["burst"].toObject();
            ensure(old.contains("azimuthTime")&&old["azimuthTime"]==current["azimuthTime"]&&old["absoluteId"]==current["absoluteId"],"对照时间或编号不一致");
            auto openRef=[&](QString suffix,GDALDataType type){
                DS r(static_cast<GDALDataset*>(GDALOpen(other.filePath(stem+suffix).toUtf8(),GA_ReadOnly)),GDALClose);
                ensure(r&&r->GetRasterXSize()==w&&r->GetRasterYSize()==h&&r->GetRasterCount()==1&&
                       r->GetRasterBand(1)->GetRasterDataType()==type,"对照栅格格式或尺寸不一致");
                return r;
            };
            refIQ=openRef(".tif",GDT_CFloat32);refMask=openRef("_validity.tif",GDT_Byte);
        }
        qint64 count=0;
        for(int y=0;y<h;y+=64){
            ensure(!stop(),"已取消");
            int n=qMin(64,h-y);
            QVector<std::complex<float>> src(w*n),dst(w*n);
            QVector<float> mag(w*n);QVector<quint8> ok(w*n);
            ensure(view.readWindow(0,y,w,n,src.data())&&check->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,n,dst.data(),w,n,GDT_CFloat32,0,0)==CE_None&&
                std::memcmp(src.constData(),dst.constData(),size_t(w)*n*sizeof(std::complex<float>))==0,"复数逐像元回读不一致");
            for(int j=0;j<n;++j){
                int left=exact?t.firstValidSample[y+j]:0,right=exact?t.lastValidSample[y+j]:w-1;
                ensure((left==-1&&right==-1)||(left>=0&&left<=right&&right<w),"有效采样范围异常");
                for(int x=0;x<w;++x){
                    int k=j*w+x;float a=std::abs(src[k]);
                    ok[k]=x>=left&&x<=right&&std::isfinite(a)&&(exact||a!=0);
                    count+=ok[k];mag[k]=ok[k]?a:NAN;
                }
            }
            if(refIQ){
                QVector<quint8> flags(w*n);
                ensure(refIQ->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,n,dst.data(),w,n,GDT_CFloat32,0,0)==CE_None&&
                    !std::memcmp(src.constData(),dst.constData(),size_t(w)*n*sizeof(std::complex<float>))&&
                    refMask->GetRasterBand(1)->RasterIO(GF_Read,0,y,w,n,flags.data(),w,n,GDT_Byte,0,0)==CE_None&&flags==ok,
                    QString("跨来源 I/Q 或掩膜不一致 %1 行块 %2").arg(base).arg(y+1));
            }
            ensure(intensity->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,n,mag.data(),w,n,GDT_Float32,0,0)==CE_None&&
                valid->GetRasterBand(1)->RasterIO(GF_Write,0,y,w,n,ok.data(),w,n,GDT_Byte,0,0)==CE_None,"辅助波段写入失败");
            progress(int(100.*(done+double(y+n)/h)/sel.size()));
        }
        CPLErrorReset();intensity.reset();valid.reset();check.reset();
        ensure(CPLGetLastErrorType()<CE_Failure&&count>0,"辅助波段写入失败或无有效像元");
        auto poly=ring(b,i);
        QJsonObject info{{"name",base},{"firstLine0",i.firstLine},{"burstNumber",i.index+1},{"validPixels",double(count)},
          {"verifiedComplexPixels",double(w)*h},{"maskSource",exact?"annotation":"finite_nonzero_estimate"},
          {"footprintAvailable",!poly.isEmpty()},{"azimuthTimeInterval",b.ann.azimuthTimeInterval},
          {"slantRangeTime",b.ann.slantRangeTime},{"azimuthSubMsUs",t.subMsUs}};
        info["stackFirstLine0"]=total;info["lines"]=h;info["samples"]=w;
        info["overlapPreviousRowsEstimate"]=overlap;info["azimuthTime"]=times.last();
        info["absoluteId"]=meta["burst"].toObject()["absoluteId"];
        info["metadata"]=base+".json";total+=h;
        if(refIQ)info["crossCheckedPixels"]=double(w)*h;
        if(!poly.isEmpty())features.append(QJsonObject{{"type","Feature"},{"properties",info},
            {"geometry",QJsonObject{{"type","Polygon"},{"coordinates",polygonCoordinates(poly)}}}});
        QJsonArray fm;
        for(auto f:b.ann.azimuthFmRates){
            QJsonArray coeff;for(double c:f.polynomial)coeff.append(c);
            fm.append(QJsonObject{{"time",f.azimuthTime.toString(Qt::ISODateWithMs)},{"t0",f.t0},{"coeff",coeff}});
        }
        if(exact){
            QJsonArray first,last;
            for(int row=0;row<h;++row){
                first.append(t.firstValidSample[row]);last.append(t.lastValidSample[row]);
            }
            meta["firstValidSample"]=first;meta["lastValidSample"]=last;
        }
        meta["fmRates"]=fm;meta["extraction"]=info;meta["swath"]=b.swath;meta["polarization"]=b.pol;
        stage::save(side,meta);items.append(info);
        auto add=[&](QString file,QString type,bool show){
            auto band=stage::band(file,b.pol,type,w,h,show);band["subSwath"]=b.swath;bands.append(band);
        };
        add(amp,"amplitude",done==0);add(mask,"validity",false);add(tif,"complex",false);++done;
    }
    stage::save(dir.filePath("burst_footprints.geojson"),{{"type","FeatureCollection"},{"features",features}});
    ensure(!stop(),"已取消");
    auto name="S1_BURST_"+dir.dirName().right(6);
    QJsonObject stack{{"continuous",continuous},{"burstCount",done},{"width",width},{"height",total},
        {"burstStartLines0",offsets},{"azimuthTimes",times},{"debursted",false},{"bursts",items},
        {"swath",b.swath},{"polarization",b.pol},{"source",source},{"crossCheck",reference}};
    if(done>1){
        stack["overlaps"]=burstOverlap::pairs(dir,items);
        stage::save(dir.filePath("burst_overlap.json"),{{"method","nearest azimuth row, common range columns, inclusive zero-based spans"},{"pairs",stack["overlaps"]}});
        auto vrt=[&](QString suffix,QString type){
            QString xml=QString("<VRTDataset rasterXSize='%1' rasterYSize='%2'><VRTRasterBand dataType='%3' band='1'>").arg(width).arg(total).arg(type);
            if(type=="Float32")xml+="<NoDataValue>nan</NoDataValue>";
            for(auto item:items){
                auto o=item.toObject();
                xml+=QString("<SimpleSource><SourceFilename relativeToVRT='1'>%1.tif</SourceFilename><SourceBand>1</SourceBand>"
                    "<SrcRect xOff='0' yOff='0' xSize='%2' ySize='%3'/><DstRect xOff='0' yOff='%4' xSize='%2' ySize='%3'/></SimpleSource>")
                    .arg((o["name"].toString()+suffix).toHtmlEscaped()).arg(width).arg(o["lines"].toInt()).arg(o["stackFirstLine0"].toInt());
            }
            QByteArray bytes=(xml+"</VRTRasterBand></VRTDataset>").toUtf8();
            auto file=(continuous?QString("subset"):QString("joint"))+suffix+".vrt";
            QSaveFile f(dir.filePath(file));
            ensure(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),"联合栅格写入失败");
            return file;
        };
        stack["complex"]=vrt("","CFloat32");stack["amplitude"]=vrt("_amplitude","Float32");
        stack["validity"]=vrt("_validity","Byte");
        stage::save(dir.filePath(continuous?"subset.json":"joint.json"),stack);
    }
    stage::publish(dir,"burst","BurstSLC",source,true,bands,{{"stack",stack},{"bursts",items},{"swath",b.swath},{"polarization",b.pol},{"sourceKind",b.source},{"directory",name}});
    auto target=QDir(dest).absoluteFilePath(name);
    for(auto json:{"burst.qsar","burst_quality.json"}){
        auto path=dir.filePath(json);auto doc=stage::read(path);auto history=doc["processingHistory"].toArray();
        ensure(!history.isEmpty(),"处理历史缺失");
        auto last=history.last().toObject();last["directory"]=name;history.replace(history.size()-1,last);
        doc["stack"]=stack;doc["processingHistory"]=history;stage::save(path,doc);
    }
    ensure(!stop(),"已取消");
    ensure(QDir().rename(tmp.path(),target),"无法发布产品目录");
    tmp.setAutoRemove(false);return target+"/burst.qsar";
}
}
