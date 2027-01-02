#pragma once
#include "io/SAFE/SlcAnnotationReader.h"
#include "io/SAFE/SafePeriod.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QMap>
#include <cpl_vsi.h>
#include <cpl_string.h>
#include <algorithm>
#include <cmath>

namespace s1meta {
struct Inventory {
    QString error,ipf,safeRoot;
    SafePeriod period;
    QJsonArray bands;
    static QByteArray bytes(const QString& file){
        auto f=VSIFOpenL(file.toUtf8().constData(),"rb");
        if(!f)return {};
        QByteArray out;char block[32768];
        while(auto n=VSIFReadL(block,1,sizeof block,f)){
            out.append(block,int(n));
            if(out.size()>64*1024*1024){out.clear();break;}
        }
        VSIFCloseL(f);return out;
    }
    static QStringList list(QString folder){
        auto names=VSIReadDir(folder.toUtf8().constData());
        QStringList out;
        for(int i=0;names&&names[i];++i)out<<QString::fromUtf8(names[i]);
        CSLDestroy(names);out.sort();return out;
    }
    struct Summary {
        QStringList identity,prfs;
        QString projection,thermal,kind,rfiMode;
        int cal=0,range=0,az=0,conversion=0;
        bool parse(const QByteArray& data){
            QXmlStreamReader xml(data);
            if(!xml.readNextStartElement())return false;
            kind=xml.name().toString();
            QMap<QString,QString> header;
            QString swath;bool down=false;
            while(!xml.atEnd()){
                xml.readNext();auto name=xml.name().toString();
                if(xml.isEndElement()&&name=="downlinkInformation")down=false;
                if(!xml.isStartElement())continue;
                if(name=="adsHeader"){
                    while(xml.readNextStartElement()){
                        auto field=xml.name().toString();
                        header.insert(field,xml.readElementText().trimmed());
                    }
                }else if(name=="downlinkInformation"){swath.clear();down=true;}
                else if(down&&name=="swath")swath=xml.readElementText();
                else if(down&&name=="prf")prfs<<swath+" "+QString::number(xml.readElementText().toDouble(),'f',6);
                else if(name=="projection")projection=xml.readElementText();
                else if(name=="rfiMitigationPerformed")rfiMode=xml.readElementText();
                else if(name=="thermalNoiseCorrectionPerformed")thermal=xml.readElementText();
                else if(name=="calibrationVector")++cal;
                else if(name=="noiseRangeVector"||name=="noiseVector")++range;
                else if(name=="noiseAzimuthVector")++az;
                else if(name=="grsrCoefficients")++conversion;
            }
            for(QString key:{"missionId","productType","polarisation","mode","swath","startTime","stopTime","absoluteOrbitNumber","missionDataTakeId","imageNumber"}){
                if(header.value(key).isEmpty())return false;
                identity<<header.value(key);
            }
            return !xml.hasError();
        }
    };
    static Inventory read(QString path){
        Inventory out;QString root=QFileInfo(path).absoluteFilePath();
        if(root.endsWith(".zip",Qt::CaseInsensitive)){
            root="/vsizip/"+root;
            QStringList roots;
            for(auto name:list(root)){
                if(name=="manifest.safe")roots<<root;
                else if(name.endsWith(".SAFE",Qt::CaseInsensitive))roots<<root+"/"+name;
            }
            if(roots.size()!=1){out.error="请选择仅包含一个 SAFE 的 ZIP";return out;}
            root=roots.first();
        }else if(QFileInfo(path).isFile())root=QFileInfo(path).absolutePath();
        out.safeRoot=root;
        const auto rawManifest=bytes(root+"/manifest.safe");
        out.period=SafePeriod::read(rawManifest);
        QXmlStreamReader manifest(rawManifest);
        QSet<QString> files;
        while(!manifest.atEnd()){
            manifest.readNext();if(!manifest.isStartElement())continue;
            auto attrs=manifest.attributes();
            if(manifest.name()=="software"&&attrs.value("name").contains("IPF"))out.ipf=attrs.value("version").toString();
            if(manifest.name()=="fileLocation"){
                QString ref=attrs.value("href").toString();
                if(ref.startsWith("./"))ref.remove(0,2);
                files.insert(ref);
            }
        }
        if(manifest.hasError()||files.isEmpty()){out.error="无法读取 manifest.safe 或文件清单为空";return out;}
        QStringList names;
        for(auto ref:files)if(ref.startsWith("annotation/s1")&&ref.count('/')==1&&ref.endsWith(".xml"))names<<ref.mid(11);
        names.sort();
        if(names.isEmpty()||names.size()>256){out.error="未找到支持的 Sentinel-1 主注释或数量超限";return out;}
        QSet<QString> keys;
        for(const auto& name:names){
            auto raw=bytes(root+"/annotation/"+name);
            Summary main;
            if(!main.parse(raw)||main.kind!="product"){out.error="主注释缺失或损坏 "+name;return out;}
            SlcAnnotationReader reader;
            if(!reader.openFromData(raw)){out.error="无法解析 "+name;return out;}
            auto a=reader.readAll();auto id=main.identity;
            auto key=id[4]+"/"+id[2]+"/"+id[9];
            if(keys.contains(key)||a.numberOfSamples<=0||a.numberOfLines<=0||a.identity.swath!=id[4]||a.identity.polarization!=id[2]||
                !name.startsWith((id[0]+"-"+id[4]+"-"+id[1]+"-"+id[2]+"-").toLower())){
                out.error="主注释身份重复、尺寸或波段不一致 "+name;return out;
            }
            keys.insert(key);
            QJsonObject row{{"key",key},{"file",name},{"mission",id[0]},{"type",id[1]},{"orbit",id[7]},
                {"start",id[5]},{"stop",id[6]},{"projection",main.projection},{"value",a.pixelValue},
                {"width",a.numberOfSamples},{"height",a.numberOfLines},{"bursts",a.burstList.size()},
                {"linesPerBurst",a.linesPerBurst},{"samplesPerBurst",a.samplesPerBurst},
                {"orbitVectors",a.orbitList.size()},{"grid",a.geolocationGrid.size()},
                {"rangeSpacing",a.rangePixelSpacing},{"azSpacing",a.azimuthPixelSpacing},
                {"azimuthFrequency",a.azimuthFrequency},{"prf",main.prfs.join(" / ")},
                {"thermal",main.thermal},{"grsr",main.conversion}};
            row["measurementPath"]=root+"/measurement/"+QFileInfo(name).completeBaseName()+".tiff";
            row["nearSeconds"]=a.slantRangeTime;
            row["samplingHz"]=a.rangeSamplingRate;
            QJsonArray times;
            for(const auto& burst:a.burstList){
                if(!burst.azimuthTime.isValid()){times={};break;}
                times.append(QString::number(burst.azimuthTime.toMSecsSinceEpoch()*1000+qMax(0,burst.subMsUs)));
            }
            row["burstTimesUs"]=times;
            QStringList processing;
            for(const auto& w:a.processing.swaths)
                processing<<QString("%1  %2 × %3 looks  %4 / %5 Hz").arg(w.swath).arg(w.rangeLooks).arg(w.azLooks).arg(w.rangeHz,0,'g',10).arg(w.azHz);
            row["processing"]=processing.join("\n");
            row["majorM"]=a.ellipsoidSemiMajor;row["minorM"]=a.ellipsoidSemiMinor;
            row["srgrFlag"]=a.processing.srgrFlag;
            row["rfiMode"]=main.rfiMode;
            row["timeCheck"]="缺少有效时间参数";
            if(a.azimuthTimeInterval>0){
                const double hz=1./a.azimuthTimeInterval;
                row["lineRate"]=hz;
                row["intervalSeconds"]=a.azimuthTimeInterval;
                if(a.azimuthFrequency>0)row["timeCheck"]=std::abs(a.azimuthFrequency-hz)>hz*1e-6?
                    "警告：XML 方位频率与行时间间隔不一致，需核对":"两者一致（相对容差 1e-6）";
            }
            double lo=180,hi=-1;
            for(const auto& g:a.geolocationGrid)if(g.incidenceAngle>0&&g.incidenceAngle<=90){
                lo=std::min(lo,double(g.incidenceAngle));hi=std::max(hi,double(g.incidenceAngle));
            }
            if(hi>=lo){row["minAngle"]=lo;row["maxAngle"]=hi;}
            for(QString role:{"calibration","noise","rfi"}){
                QString ref="annotation/"+QString(role=="rfi"?"rfi":"calibration")+"/"+role+"-"+name;
                if(!files.contains(ref)){row[role]="清单未列出";continue;}
                Summary side;
                if(!side.parse(bytes(root+"/"+ref))||side.kind!=role||side.identity!=main.identity){
                    row[role]="缺失、损坏或身份冲突";continue;
                }
                if((role=="calibration"&&!side.cal)||(role=="noise"&&!side.range)){row[role]="缺少向量";continue;}
                row[role]="头信息匹配";
                if(role=="calibration")row["calVectors"]=side.cal;
                if(role=="noise"){row["rangeVectors"]=side.range;row["azVectors"]=side.az;}
            }
            out.bands.append(row);
        }
        return out;
    }
};
}
