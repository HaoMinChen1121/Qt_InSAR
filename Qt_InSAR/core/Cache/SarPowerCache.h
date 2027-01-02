#pragma once
#include <cstring>
#include "renderers/SarDisplayEngine.h"
#include <QCache>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QSaveFile>

namespace sarDisplay {
struct PowerPair { QVector<float> a,b; };
inline QString fingerprint(const Recipe& s){
    QByteArray bytes("mean-v1");
    auto add=[&](QString path){
        QFileInfo f(path);
        bytes+='|';bytes+=path.toUtf8();bytes+=':';
        bytes+=QByteArray::number(f.size());bytes+=':';
        bytes+=QByteArray::number(f.lastModified().toMSecsSinceEpoch());
    };
    add(s.a.path);add(s.a.mask);
    if(s.mode){add(s.b.path);add(s.b.mask);}
    return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
}
struct PowerCache {
    QMutex mutex;
    QCache<QString,PowerPair> memory{96*1024};
    QString root=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    qint64 added=0;
    PowerCache(){
        if(!root.isEmpty()){
            root+="/sar-mean-v1";
            if(!QDir().mkpath(root))root.clear();
        }
    }
    void trim(){
        if(root.isEmpty())return;
        QDir d(root);
        qint64 total=0;
        for(auto f:d.entryInfoList(QStringList{"*.pwr"},QDir::Files|QDir::NoSymLinks,QDir::Time)){
            total+=f.size();
            if(total>1024LL*1024*1024)QFile::remove(f.absoluteFilePath());
        }
    }
    bool fetch(QString key,int count,bool dual,bool disk,PowerPair& p){
        {QMutexLocker l(&mutex);if(auto ptr=memory.object(key)){p=*ptr;return true;}}
        if(!disk||root.isEmpty())return false;
        QFile f(root+"/"+key+".pwr");
        int bytes=count*sizeof(float);
        if(!f.open(QIODevice::ReadOnly)||f.size()!=32+bytes*(dual?2:1))return false;
        auto hash=f.read(32),raw=f.readAll();
        if(raw.size()!=bytes*(dual?2:1)||hash!=QCryptographicHash::hash(raw,QCryptographicHash::Sha256))return false;
        p.a.resize(count);std::memcpy(p.a.data(),raw.constData(),bytes);
        if(dual){p.b.resize(count);std::memcpy(p.b.data(),raw.constData()+bytes,bytes);}
        store(key,p,false);return true;
    }
    void store(QString key,const PowerPair& p,bool disk){
        int bytes=(p.a.size()+p.b.size())*sizeof(float);
        {QMutexLocker l(&mutex);memory.insert(key,new PowerPair(p),1+bytes/1024);}
        if(!disk||root.isEmpty())return;
        QByteArray raw(reinterpret_cast<const char*>(p.a.constData()),p.a.size()*sizeof(float));
        if(!p.b.isEmpty())raw.append(reinterpret_cast<const char*>(p.b.constData()),p.b.size()*sizeof(float));
        QSaveFile f(root+"/"+key+".pwr");
        if(f.open(QIODevice::WriteOnly)&&f.write(QCryptographicHash::hash(raw,QCryptographicHash::Sha256))==32&&
           f.write(raw)==bytes&&f.commit()){
            QMutexLocker l(&mutex);added+=bytes+32;
            if(added>=32*1024*1024){added=0;trim();}
        }
    }
};
inline PowerCache& powerCache(){static PowerCache cache;return cache;}

// Divide into exact source-cell groups, including incomplete edge groups.
// Joint validity makes VV and VH averages refer to the same source samples.
inline QImage displayTile(Recipe s,QRect r,int stride,Cancel stop){
    if(stop->load()||stride<1||r.isEmpty())return {};
    QSize size((r.width()-1)/stride+1,(r.height()-1)/stride+1);
    int n=size.width()*size.height();
    QString key=fingerprint(s)+QString("_%1_%2_%3_%4_%5").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()).arg(stride);
    PowerPair p;
    auto& cache=powerCache();
    if(!cache.fetch(key,n,s.mode!=0,stride>1,p)){
        if(stride==1){
            if(!window(s.a,r,size,p.a,stop)||(s.mode&&!window(s.b,r,size,p.b,stop)))return {};
        }else{
            QVector<double> sum(n,0.),other(n,0.);
            QVector<int> counts(n,0);
            int lines=qBound(1,1048576/r.width(),512);
            QVector<float> a,b;Handles first,second;
            for(int y=0;y<r.height();y+=lines){
                QRect strip(r.x(),r.y()+y,r.width(),qMin(lines,r.height()-y));
                if(!window(s.a,strip,strip.size(),a,stop,&first)||(s.mode&&!window(s.b,strip,strip.size(),b,stop,&second)))return {};
                for(int j=0;j<strip.height();++j){
                    if(stop->load())return {};
                    int base=(y+j)/stride*size.width();
                    for(int x=0;x<strip.width();++x){
                        int i=j*r.width()+x;
                        if(!std::isfinite(a[i])||(s.mode&&!std::isfinite(b[i])))continue;
                        int k=base+x/stride;
                        ++counts[k];sum[k]+=a[i];if(s.mode)other[k]+=b[i];
                    }
                }
            }
            p.a.resize(n);if(s.mode)p.b.resize(n);
            for(int k=0;k<n;++k){
                p.a[k]=counts[k]?float(sum[k]/counts[k]):NAN;
                if(s.mode)p.b[k]=counts[k]?float(other[k]/counts[k]):NAN;
            }
        }
        if(stop->load())return {};
        cache.store(key,p,stride>1);
    }
    return colorize(s,size,p.a,p.b,stop);
}
}
