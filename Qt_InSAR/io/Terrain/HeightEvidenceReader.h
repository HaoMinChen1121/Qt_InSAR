#pragma once
#include "domain/terrain/HeightEvidence.h"
#include <QFile>
#include <QXmlStreamReader>

namespace terrain {
inline void readHeightEvidence(HeightEvidence &ev, const QString& path){
    QFileInfo f(path);
    ev.family=ev.familyOf(f);
    auto stem=f.completeBaseName();
    if(stem.endsWith("_dem",Qt::CaseInsensitive)||stem.endsWith(".dem",Qt::CaseInsensitive))stem.chop(4);
    ev.scene=stem;ev.parseScene();
    if(ev.family.isEmpty()&&stem==f.completeBaseName()&&stem.compare("dem",Qt::CaseInsensitive)!=0)return;
    QStringList candidates{stem+".txt",stem+".README.md.txt",stem+".xml",f.fileName()+".xml"};
    if(ev.family.startsWith("HyP3"))candidates<<stem+".log";
    for(auto name:candidates){
        QFile file(f.dir().filePath(name));
        if(!file.exists())continue;
        ev.files<<name;
        if(!file.open(QIODevice::ReadOnly)||file.size()>4194304){ev.bad=true;continue;}
        auto bytes=file.read(4194305);
        if(bytes.size()!=file.size()){ev.bad=true;continue;}
        ev.digests.insert(name,QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()));
        if(name.endsWith(".log")){ev.parseLog(QString::fromUtf8(bytes));continue;}
        if(name.endsWith(".xml")){
            QXmlStreamReader xml(bytes);
            while(!xml.atEnd()){
                xml.readNext();
                if(xml.isDTD()){ev.bad=true;break;}
                if(!xml.isStartElement())continue;
                auto k=xml.name().toString();
                if(ev.family.startsWith("HyP3")&&(k=="idAbs"||k=="statement"||k=="envirDesc"||k=="pubDate")){
                    auto value=xml.readElementText(QXmlStreamReader::IncludeChildElements);
                    if(k=="pubDate")ev.details["发布日期"]=value.trimmed();
                    else ev.narrative(value,"XML");
                    continue;
                }
                if(QStringList{"dem_source","demSource","geoidCorrection","geoid_correction","verticalDatum","vertical_datum","heightType"}.contains(k,Qt::CaseInsensitive))
                    ev.field(k,xml.readElementText());
            }
            if(xml.hasError())ev.bad=true;
        }else{
            static const QRegularExpression kv(R"(^\s*([^:=]{1,60})[:=]\s*(.+)$)");
            auto text=QString::fromUtf8(bytes);
            if(ev.family.isEmpty()&&text.contains("HyP3",Qt::CaseInsensitive))ev.family="HyP3";
            if(ev.family.startsWith("HyP3")&&name.endsWith(".README.md.txt"))ev.narrative(text,"README");
            for(const auto& line:text.split('\n')){
                auto a=kv.match(line);
                if(a.hasMatch())ev.field(a.captured(1),a.captured(2));
            }
        }
    }
}
}
