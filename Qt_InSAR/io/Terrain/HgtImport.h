#pragma once
#include "io/Terrain/HgtReader.h"
#include <stdexcept>

namespace terrain {
// Only copy recognized data members into a fresh, durable user-selected directory.
inline QString extractHgt(const QString& zip,const QString& folder){
    auto h=HgtFiles::locate(zip);
    Raster raster;
    if(!h.zipped||!HgtReader::archive(QFileInfo(zip).fileName())||!h.problem.isEmpty()||!raster.open(h.source))
        throw std::runtime_error("无法打开单瓦片 HGT 压缩包");
    const auto id=HgtReader().identify(QFileInfo(zip),raster.m);
    if(!id.matched())throw std::runtime_error(id.errors.join("、").toUtf8().constData());
    QDir dir(folder);
    auto dest=dir.absoluteFilePath(h.outputName());
    if(QFileInfo::exists(dest))throw std::runtime_error("目标子目录已存在，请另选目录");
    QTemporaryDir stage(dir.absoluteFilePath(".hgt-XXXXXX"));
    if(!stage.isValid())throw std::runtime_error("不能建立临时目录");
    QStringList members=id.assets;
    members.prepend(h.member);
    for(const auto& name:members){
        const auto path=h.sibling(name);
        const auto bytes=HgtFiles::size(path);
        QFile out(stage.filePath(name));
        if(bytes<=0 || bytes>25934402 || !out.open(QIODevice::WriteOnly|QIODevice::NewOnly))
            throw std::runtime_error("文件长度或输出路径异常");
        VSILFILE* stream=VSIFOpenL(path.toUtf8().constData(),"rb");
        if(!stream)throw std::runtime_error("无法打开 ZIP 条目");
        QByteArray block(65536,0);
        qint64 left=bytes;
        while(left>0){
            const auto count=qMin<qint64>(left,block.size());
            if(VSIFReadL(block.data(),1,count,stream)!=size_t(count)||out.write(block.constData(),count)!=count)break;
            left-=count;
        }
        if(VSIFCloseL(stream)!=0||left||!out.flush())throw std::runtime_error("ZIP 数据读取或写入失败");
    }
    if(!dir.rename(stage.path(),dest))throw std::runtime_error("无法提交地形目录");
    stage.setAutoRemove(false);
    return QDir(dest).filePath(h.member);
}
}
