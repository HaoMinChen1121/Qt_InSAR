#pragma once
#include "dataaccess/annotation/S1Inventory.h"
#include <QDomDocument>
#include <stdexcept>
namespace grd {
using Values=std::vector<double>;
// Avoid allocating a QString for every successful per-pixel geometry check.
template<size_t N> inline void require(bool ok,const char (&msg)[N]){
    if(!ok)throw std::runtime_error(msg);
}
inline void require(bool ok,QString msg){
    if(!ok)throw std::runtime_error(msg.toUtf8().constData());
}
inline int integer(QDomElement e,QString key){
    bool ok=false;int n=e.firstChildElement(key).text().toInt(&ok);
    require(ok&&n>=0,"无效坐标 "+key);return n;
}
inline Values numbers(QDomElement parent,QString name,bool axis=false){
    auto e=parent.firstChildElement(name);
    auto fields=e.text().simplified().split(' ',Qt::SkipEmptyParts);
    require(!fields.isEmpty()&&fields.size()==e.attribute("count").toInt(),"数组长度错误 "+name);
    Values a;
    for(auto field:fields){
        bool ok=false;double x=field.toDouble(&ok);
        require(ok&&std::isfinite(x)&&x>=0&&(!axis||(x==std::floor(x)&&(a.empty()||x>a.back()))),"数值或坐标顺序错误 "+name);
        a.push_back(x);
    }
    return a;
}
struct Curve {
    Values x,v;
    Curve(QDomElement e,QString axis,QString key):x(numbers(e,axis,true)),v(numbers(e,key)){
        require(x.size()==v.size(),"格网不等长 "+key);
    }
    double at(double p)const{
        if(p<=x.front())return v.front();
        if(p>=x.back())return v.back();
        auto j=std::upper_bound(x.begin(),x.end(),p)-x.begin();
        return v[j-1]+(v[j]-v[j-1])*((p-x[j-1])/(x[j]-x[j-1]));
    }
};
struct Table {
    Values lines;
    std::vector<Values> rows;
    void add(QDomElement e,QString key,int width,bool positive){
        int y=integer(e,"line");Curve c(e,"pixel",key);
        require((lines.empty()||y>lines.back())&&c.x.front()==0&&c.x.back()>=width-1,"LUT 覆盖或行序错误 "+key);
        if(positive)require(*std::min_element(c.v.begin(),c.v.end())>0,"定标因子必须大于零");
        lines.push_back(y);rows.emplace_back(width);
        for(int x=0;x<width;++x)rows.back()[x]=c.at(x);
    }
    void line(int y,Values& out)const{
        require(!lines.empty()&&y>=lines.front()&&y<=lines.back(),"LUT 未覆盖当前行");
        auto j=std::lower_bound(lines.begin(),lines.end(),y)-lines.begin();
        if(lines[j]==y){out=rows[j];return;}
        double t=(y-lines[j-1])/(lines[j]-lines[j-1]);
        out.resize(rows[j].size());
        for(size_t i=0;i<out.size();++i)out[i]=rows[j-1][i]+t*(rows[j][i]-rows[j-1][i]);
    }
};
struct Block {
    int left,right,top,bottom;
    Curve az;
    Block(QDomElement e):left(integer(e,"firstRangeSample")),right(integer(e,"lastRangeSample")),
        top(integer(e,"firstAzimuthLine")),bottom(integer(e,"lastAzimuthLine")),az(e,"line","noiseAzimuthLut"){
        require(left<=right&&top<=bottom&&az.x.front()>=top&&az.x.back()<=bottom,"方位噪声范围异常");
    }
};
inline QList<QDomElement> vectors(QDomElement root,QString tag){
    auto list=root.firstChildElement(tag+"List");QList<QDomElement> out;
    for(auto e=list.firstChildElement(tag);!e.isNull();e=e.nextSiblingElement(tag))out<<e;
    require(!out.isEmpty()&&list.attribute("count").toInt()==out.size(),"向量个数错误 "+tag);
    return out;
}
inline QDomElement xml(QString path){
    QDomDocument doc;auto data=s1meta::Inventory::bytes(path);
    require(!data.contains("<!DOCTYPE")&&doc.setContent(data),"无法读取 "+path);
    return doc.documentElement();
}
inline QStringList factors(){return {"sigmaNought","betaNought","gamma","dn"};}
struct Lut {
    QMap<QString,Table> cal;
    Table noise;
    std::vector<Block> blocks;
    bool legacy=false;
    void load(QString folder,QString name,int width,bool correct){
        auto c=xml(folder+"/calibration-"+name);
        for(auto v:vectors(c,"calibrationVector"))
            for(auto key:factors())cal[key].add(v,key,width,true);
        if(!correct)return;
        auto n=xml(folder+"/noise-"+name);
        legacy=!n.firstChildElement("noiseVectorList").isNull();
        for(auto v:vectors(n,legacy?"noiseVector":"noiseRangeVector"))
            noise.add(v,legacy?"noiseLut":"noiseRangeLut",width,false);
        if(!legacy)for(auto v:vectors(n,"noiseAzimuthVector"))blocks.emplace_back(v);
    }
    void noiseLine(int y,Values& out)const{
        Values base;noise.line(y,base);
        if(legacy){out=std::move(base);return;}
        out.assign(base.size(),-1);
        for(auto& b:blocks)if(y>=b.top&&y<=b.bottom){
            double f=b.az.at(y);
            require(b.right<int(base.size()),"方位噪声范围越界");
            for(int x=b.left;x<=b.right;++x){
                if(out[x]>=0)throw std::runtime_error("方位噪声区块重叠");
                out[x]=base[x]*f;
            }
        }
    }
};
}
