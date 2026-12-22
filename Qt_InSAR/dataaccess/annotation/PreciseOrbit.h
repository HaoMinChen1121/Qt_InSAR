#pragma once
#include "domain/OrbitInfo.h"
#include <QDir>
#include <QFile>
#include <QMap>
#include <QXmlStreamReader>
#include <QRegularExpression>
#include <cmath>
#include <stdexcept>

namespace poe {
struct Arc { QString file; QList<OrbitStateVector> vectors; };
inline void require(bool ok,const QString& why) {
    if(!ok)throw std::runtime_error(why.toUtf8().constData());
}
inline QDateTime utc(QString s) {
    if(s.startsWith("UTC="))s.remove(0,4);
    auto t=QDateTime::fromString(s.left(19)+"Z",Qt::ISODate);
    require(t.isValid(),"Invalid POEORB UTC");
    return t;
}
// Select a complete arc, with guard samples for zero-Doppler iteration.
// All times are absolute UTC. Never extrapolate a short orbit.
inline Arc read(const QString& path,const QString& mission,const QDateTime& start) {
    QFile f(path);
    require(f.open(QIODevice::ReadOnly),"Cannot open "+path);
    QXmlStreamReader xml(&f);
    Arc out;out.file=QFileInfo(path).fileName();
    QMap<QString,QString> header;
    while(!xml.atEnd()){
        xml.readNext();
        if(!xml.isStartElement())continue;
        const QString key=xml.name().toString();
        if(key=="Mission" || key=="File_Type" || key=="Ref_Frame" || key=="Time_Reference" ||
           key=="Validity_Start" || key=="Validity_Stop")header[key]=xml.readElementText();
        if(key!="OSV")continue;
        OrbitStateVector v{};
        int count=0;bool nominal=false;
        while(xml.readNextStartElement()){
            const QString k=xml.name().toString();
            const QString unit=xml.attributes().value("unit").toString();
            const QString value=xml.readElementText().trimmed();
            if(k=="UTC"){
                v.utcTime=utc(value);
                QString us=value.section('.',1,1).left(6).leftJustified(6,'0');
                bool ok=false;int fraction=us.toInt(&ok);
                require(ok,"Invalid POEORB fractional UTC");
                v.utcTime=v.utcTime.addMSecs(fraction/1000);v.subMsUs=fraction%1000;
            }else if(k=="Quality")nominal=value=="NOMINAL";
            else {
                double* dst=k=="X"?&v.x:k=="Y"?&v.y:k=="Z"?&v.z:k=="VX"?&v.vx:k=="VY"?&v.vy:k=="VZ"?&v.vz:nullptr;
                if(!dst)continue;
                bool ok=false;*dst=value.toDouble(&ok);
                require(ok && std::isfinite(*dst) && unit==(k.size()==1?"m":"m/s"),"Invalid POEORB vector or unit");
                ++count;
            }
        }
        require(v.utcTime.isValid(),"Missing OSV UTC");
        const auto ms=start.msecsTo(v.utcTime);
        if(ms < -80000 || ms > 115000) continue;
        const double r=std::hypot(v.x,v.y,v.z), speed=std::hypot(v.vx,v.vy,v.vz);
        require(nominal && count==6 && r>6.8e6 && r<7.3e6 && speed>7000 && speed<8000,"Bad POEORB state");
        if(!out.vectors.empty()){
            const auto& prev=out.vectors.last();
            require(prev.utcTime.msecsTo(v.utcTime)*1000+v.subMsUs-prev.subMsUs==10000000,"POEORB cadence or gap");
            const auto& first=out.vectors.first();
            v.relativeTime=first.utcTime.msecsTo(v.utcTime)*.001+(v.subMsUs-first.subMsUs)*1e-6;
        }
        out.vectors.append(v);
    }
    require(!xml.hasError() && header["Mission"]=="Sentinel-"+mission.mid(1) &&
        header["File_Type"]=="AUX_POEORB" && header["Ref_Frame"]=="EARTH_FIXED" &&
        header["Time_Reference"]=="UTC" && utc(header["Validity_Start"])<=start.addSecs(-10) &&
        utc(header["Validity_Stop"])>=start.addSecs(50) && out.vectors.size()>=8 &&
        out.vectors.first().utcTime<=start.addSecs(-10) && out.vectors.last().utcTime>=start.addSecs(50),
        "Invalid POEORB header or coverage: "+path);
    return out;
}
inline Arc find(QString product,QString mission,QDateTime start) {
    const QString root=qEnvironmentVariable("INSAR_POEORB_DIR");
    QDir folder(root.isEmpty()?QFileInfo(product).absolutePath()+"/POEORB":root);
    if(!folder.exists() && root.isEmpty())return {};
    require(folder.exists() && folder.isReadable() && start.isValid(),"Invalid POEORB directory or acquisition time");
    QRegularExpression re("^"+QRegularExpression::escape(mission)+"_OPER_AUX_POEORB_.*_V([0-9]{8}T[0-9]{6})_([0-9]{8}T[0-9]{6})[.]EOF$");
    auto parse=[](QString s){auto t=QDateTime::fromString(s,"yyyyMMddTHHmmss");t.setTimeSpec(Qt::UTC);return t;};
    for(auto name:folder.entryList(QDir::Files,QDir::Name|QDir::Reversed)){
        auto m=re.match(name);
        if(m.hasMatch() && parse(m.captured(1))<=start.addSecs(-10) && parse(m.captured(2))>=start.addSecs(50))
            return read(folder.filePath(name),mission,start);
    }
    require(root.isEmpty(),"No covering POEORB in "+root+" for "+mission+" "+start.toString(Qt::ISODate));
    return {};
}
}
