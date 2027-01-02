#include "io/Terrain/TerrainProfileStore.h"
#pragma once
#include "io/Terrain/TerrainStore.h"
#include "ui/Dialogs/Terrain/TerrainDialog.h"
#include <QHash>
#include <QListWidget>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace terrain {
// Run potentially large raster checksums outside the GUI thread.
template<class Job> TerrainProduct checkedIO(QWidget* parent,Job job){
    QProgressDialog progress(QStringLiteral("正在校验地形文件与空间参考…"),QString(),0,0,parent);
    progress.setWindowTitle(QStringLiteral("数字高程产品"));
    progress.setWindowModality(Qt::ApplicationModal);
    progress.setCancelButton(nullptr);
    progress.setWindowFlag(Qt::WindowCloseButtonHint,false);
    progress.setMinimumDuration(0);
    QFutureWatcher<void> watcher;
    TerrainProduct result;
    std::exception_ptr error;
    QObject::connect(&watcher,&QFutureWatcher<void>::finished,&progress,&QDialog::accept);
    watcher.setFuture(QtConcurrent::run([&]{
        try{result=job();}catch(...){error=std::current_exception();}
    }));
    if(!watcher.isFinished())progress.exec();
    watcher.waitForFinished();
    if(error)std::rethrow_exception(error);
    return result;
}

class TerrainProducts {
    QHash<QString,TerrainProduct> byPath;
    static QString key(const QString& path){return QFileInfo(path).canonicalFilePath();}
public:
    void forget(const QString& path){byPath.remove(key(path));}
    const TerrainProduct* find(const QString& path)const{
        auto it=byPath.constFind(key(path));
        return it==byPath.constEnd() || it->identity!=TerrainProfile::key(path)?nullptr:&it.value();
    }
    void remember(const TerrainProduct& p){byPath.insert(key(p.path),p);}
    QString restore(QWidget* parent,const QString& file){
        try{
            auto p=checkedIO(parent,[file]{return TerrainStore::read(file);});
            auto settings=p.profile;
            if(!configure(parent,p.path,settings,false,true))return {};
            if(settings.json()!=p.profile.json()){
                if(settings.grid!=p.profile.grid)p.gridDigest.clear();
                p.profile=settings;
                p.record("reviewedManifest");
            }
            remember(p);
            return p.path;
        }catch(const std::exception& e){
            QMessageBox::warning(parent,QStringLiteral("地形产品恢复失败"),QString::fromUtf8(e.what()));
            return {};
        }
    }
    bool saveAs(QWidget* parent,const QString& path,QJsonObject display={}){
        TerrainProfile profile;
        if(!terrain::ProfileStore::load(path,profile) && !configure(parent,path,profile,false))return false;
        auto folder=QFileDialog::getExistingDirectory(parent,QStringLiteral("选择新目录保存 terrain.qsar（仅引用原始文件）"));
        if(folder.isEmpty())return false;
        auto target=QDir(folder).filePath("terrain.qsar");
        try{
            auto previous=find(path);
            TerrainProduct snapshot;
            if(previous)snapshot=*previous;
            bool existing=previous!=nullptr;
            auto result=checkedIO(parent,[=]{return TerrainStore::save(target,path,profile,existing?&snapshot:nullptr,display);});
            remember(result);
            QMessageBox::information(parent,QStringLiteral("地形产品已保存"),target+QStringLiteral("\n移动时请同时保留栅格、附属文件及改正格网的相对位置。"));
            return true;
        }catch(const std::exception& e){
            QMessageBox::warning(parent,QStringLiteral("地形产品保存失败"),QString::fromUtf8(e.what()));
            return false;
        }
    }
};
}
