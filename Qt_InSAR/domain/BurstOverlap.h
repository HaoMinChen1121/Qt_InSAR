#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
namespace burstOverlap {
// Each span is [previous local row, current local row, first column, last column] inclusive.
inline QJsonObject measure(QJsonObject previous,QJsonObject current,QJsonObject a,QJsonObject b){
    int n=current["overlapPreviousRowsEstimate"].toInt(),h=previous["lines"].toInt(),w=current["samples"].toInt();
    QJsonObject result{{"previous",previous["burstNumber"]},{"current",current["burstNumber"]},
                       {"theoreticalRows",n},{"available",false}};
    if(n<=0||n>=h||current["lines"].toInt()!=h||previous["samples"].toInt()!=w||
       current["burstNumber"].toInt()!=previous["burstNumber"].toInt()+1)return result;
    auto l=a["firstValidSample"].toArray(),r=a["lastValidSample"].toArray();
    auto u=b["firstValidSample"].toArray(),v=b["lastValidSample"].toArray();
    if(l.size()!=h||r.size()!=h||u.size()!=h||v.size()!=h)return result;
    QJsonArray spans;
    qint64 pixels=0;
    for(int j=0;j<n;j++){
        int i=h-n+j;
        int x=l[i].toInt(-2),y=r[i].toInt(-2),p=u[j].toInt(-2),q=v[j].toInt(-2);
        auto ok=[w](int f,int t){return (f==-1&&t==-1)||(f>=0&&f<=t&&t<w);};
        if(!ok(x,y)||!ok(p,q))return result;
        int left=qMax(x,p),right=qMin(y,q);
        if(left<0||left>right)continue;
        spans.append(QJsonValue(QJsonArray{i,j,left,right}));
        pixels+=right-left+1;
    }
    result["available"]=true;result["spans0"]=spans;result["validRows"]=spans.size();
    result["validPixels"]=double(pixels);result["validPercent"]=100.*pixels/(double(w)*n);
    return result;
}
inline QJsonArray pairs(QDir dir,QJsonArray rows){
    QJsonArray out;
    QJsonObject prev,a;
    for(auto row:rows){
        auto curr=row.toObject();auto name=curr["metadata"].toString();
        QJsonObject b;
        QFile f(dir.filePath(name));
        if(name==QFileInfo(name).fileName()&&name.endsWith(".json")&&f.open(QIODevice::ReadOnly))
            b=QJsonDocument::fromJson(f.readAll()).object();
        if(!prev.isEmpty())out.append(measure(prev,curr,a,b));
        prev=curr;a=b;
    }
    return out;
}
}
