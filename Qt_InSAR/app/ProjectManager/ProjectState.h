#pragma once
#include <QDir>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <cmath>
#include <stdexcept>
namespace spatial {
struct ProjectState {
    QString project,canvas;
    bool following=true;
    double x=0,y=0,scale=1;
    QStringList files;
    QJsonArray backscatterRefs;
    QJsonObject sarAnalysis;
    static void require(bool ok){
        if(!ok)throw std::runtime_error("空间工程格式、版本、视图参数或文件读写异常");
    }
    void validate()const{
        require(backscatterRefs.size()<=256);
        if(!backscatterRefs.isEmpty()&&files.isEmpty()&&project.isEmpty()&&canvas.isEmpty())return;
        require(!project.trimmed().isEmpty() && (following||!canvas.trimmed().isEmpty())
            && std::isfinite(x)&&std::isfinite(y)&&std::isfinite(scale)&&scale>0&&files.size()<=4096);
    }
    void save(const QString& path)const{
        validate();
        QJsonArray refs;
        auto base=QFileInfo(path).absoluteDir();
        for(const auto& f:files)refs.append(base.relativeFilePath(f));
        QJsonObject obj{{"format","InSAR-Spatial"},{"version",1},{"project",project},
            {"canvas",following?project:canvas},{"following",following},{"x",x},{"y",y},
            {"scale",scale},{"files",refs},{"backscatter",backscatterRefs},{"sarAnalysis",sarAnalysis}};
        auto bytes=QJsonDocument(obj).toJson();
        QSaveFile f(path);
        require(bytes.size()<=8388608&&f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit());
    }
    static ProjectState read(const QString& path){
        QFile f(path);
        require(f.open(QIODevice::ReadOnly)&&f.size()<=8388608);
        auto o=QJsonDocument::fromJson(f.readAll()).object();
        require(o["format"]=="InSAR-Spatial"&&o["version"]==1&&o["files"].isArray()
            &&(!o.contains("following")||o["following"].isBool())&&o["x"].isDouble()&&o["y"].isDouble());
        ProjectState s;
        s.sarAnalysis=o["sarAnalysis"].toObject();
        s.backscatterRefs=o["backscatter"].toArray();
        s.project=o["project"].toString();
        s.following=o["following"].toBool(true);
        s.canvas=s.following?s.project:o["canvas"].toString();
        s.x=o["x"].toDouble();s.y=o["y"].toDouble();s.scale=o["scale"].toDouble();
        auto base=QFileInfo(path).absoluteDir();
        for(auto v:o["files"].toArray()){
            auto name=v.toString();
            require(!name.isEmpty()&&!name.contains(QChar(0))&&!name.contains('|'));
            s.files<<QDir::cleanPath(base.absoluteFilePath(name));
        }
        s.validate();return s;
    }
};
}
