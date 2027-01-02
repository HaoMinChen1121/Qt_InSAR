#pragma once
#include <QXmlStreamReader>
#include <QDateTime>
#include <QRegularExpression>
namespace s1meta {
struct SafePeriod {
    QString start,stop;
    static QDateTime utc(QString s){
        if(!s.endsWith('Z'))s+='Z';
        return QDateTime::fromString(s,Qt::ISODateWithMs);
    }
    static QString normalized(QString s){
        static const QRegularExpression re(R"(^(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)(?:\.(\d{1,6}))?Z?$)");
        auto m=re.match(s.trimmed());
        if(!m.hasMatch())return {};
        auto stamp=m.captured(1)+"."+m.captured(2).leftJustified(6,'0')+"Z";
        return utc(stamp).isValid()?stamp:QString();
    }
    static SafePeriod read(const QByteArray& xml){
        QXmlStreamReader r(xml);SafePeriod p;int periods=0;
        while(!r.atEnd()){
            r.readNext();
            if(!r.isStartElement()||r.name()!="acquisitionPeriod")continue;
            if(++periods>1)return {};
            while(r.readNextStartElement()){
                if(r.name()=="startTime"&&p.start.isEmpty())p.start=normalized(r.readElementText());
                else if(r.name()=="stopTime"&&p.stop.isEmpty())p.stop=normalized(r.readElementText());
                else if(r.name()=="startTime"||r.name()=="stopTime")return {};
                else r.skipCurrentElement();
            }
        }
        if(r.hasError()||p.start.isEmpty()||p.stop<p.start)return {};
        return p;
    }
};
}
