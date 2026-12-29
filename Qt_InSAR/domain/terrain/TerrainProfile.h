#pragma once
#include <QSettings>
#include <QRegularExpression>
#include <QFileInfo>
#include <QJsonObject>
#include <QDateTime>
#include <QCryptographicHash>
#include <cmath>

// Input values are physical heights after the raster scale/offset is applied.
struct TerrainProfile {
    QString kind="DEM",datum="unknown",grid,source;
    double metres=1;
    QString userProduct;
    bool gridBlocked=false;
    // Local consent is not imported from a portable QSAR manifest.
    QString reviewedGrid;
    QString reviewKey()const{
        if(!needsGrid()||grid.isEmpty())return {};
        return datum+"|"+grid+"|"+key(grid);
    }
    bool reviewed()const{return !reviewedGrid.isEmpty()&&reviewedGrid==reviewKey();}
    bool needsGrid() const { return datum=="EGM96" || datum=="EGM2008" || datum=="normal"; }
    bool ready() const {
        if(gridBlocked && (datum!="ellipsoid"||metres!=1||!grid.isEmpty()))return false;
        return ((datum=="ellipsoid" && grid.isEmpty()) || (needsGrid() && !grid.isEmpty()))
            && (metres==1 || metres==0.3048 || metres==1200./3937.);
    }
    QJsonObject json() const {
        QJsonObject obj={{"kind",kind},{"verticalDatum",datum},{"metresPerUnit",metres},{"source",source},
            {"correctionGrid",grid},{"conversion",datum=="ellipsoid"?"identity":datum=="normal"?"h=Hnormal+zeta":
                needsGrid()?"h=H+N":"unconfirmed"}};
        if(!userProduct.isEmpty())obj["userProduct"]=userProduct;
        if(gridBlocked)obj["gridBlocked"]=true;
        return obj;
    }
    static QString key(const QString& path){
        QFileInfo f(path);
        auto s=f.canonicalFilePath()+"|"+QString::number(f.size())+"|"+QString::number(f.lastModified().toMSecsSinceEpoch());
        return "terrain63/"+QString::fromLatin1(QCryptographicHash::hash(s.toUtf8(),QCryptographicHash::Sha256).toHex());
    }
    bool save(const QString& path) const {
        QSettings s("Qt_InSAR","Terrain");
        s.beginGroup(key(path));
        s.setValue("profile",json().toVariantMap());
        s.setValue("reviewedGrid",reviewedGrid);
        s.sync();return s.status()==QSettings::NoError;
    }
    static bool load(const QString& path,TerrainProfile& p){
        if(!QFileInfo(path).isFile())return false;
        QSettings s("Qt_InSAR","Terrain");
        s.beginGroup(key(path));
        auto m=s.value("profile").toMap();
        if(m.isEmpty())return false;
        p.reviewedGrid=s.value("reviewedGrid").toString();
        p.kind=m["kind"].toString();p.datum=m["verticalDatum"].toString();
        p.metres=m["metresPerUnit"].toDouble();p.grid=m["correctionGrid"].toString();
        p.gridBlocked=m.value("gridBlocked").toBool();
        p.userProduct=m["userProduct"].toString();
        p.source=m["source"].toString();
        return true;
    }
};

namespace terrain {
    inline bool isTerrainQuality(const QString& path){
        static const QRegularExpression pattern(R"((?:^ALPSMLC30_.*_(?:MSK|STK)|^COPERNICUS_DSM_.*_(?:HEM|EDM|FLM|WBM)|^S1.*_RTC.*_LS_MAP)\.TIFF?$|\.(NUM|SWB)$)");
        return pattern.match(QFileInfo(path).fileName().toUpper()).hasMatch();
    }
}
