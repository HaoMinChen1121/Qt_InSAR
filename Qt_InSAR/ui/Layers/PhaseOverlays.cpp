#include "ui/mainwindow.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <gdal_priv.h>
#include <memory>
#include <qgscoordinatetransform.h>
#include <qgsgeometry.h>
#include <qgsmapcanvas.h>
#include <qgsproject.h>
#include <qgsrubberband.h>
#include "app/ApplicationController.h"
#include "products/Stage.h"
#include "ui/Map/MapCanvasWidget.h"
#include "ui/Metadata/LosLegend.h"

void MainWindow::resetLosView()
{
    asfBand.clear();
    qDeleteAll(burstFrames);
    burstFrames.clear();
    burstFiles.clear();
    if (losFrame)
        losFrame->hide();
    if (losLegend) {
        losLegend->band.clear();
        losLegend->limit = 0;
        losLegend->update();
    }
}

void MainWindow::showReferenceFrames(const QString& path, const QJsonObject& doc)
{
    auto roi = doc["referenceXYWH0"].toArray();
    if (roi.size() == 4) {
        auto ds = std::unique_ptr<GDALDataset, decltype(&GDALClose)>(
            static_cast<GDALDataset*>(GDALOpen(path.toUtf8(), GA_ReadOnly)), GDALClose);
        double gt[6];
        if (ds && ds->GetGeoTransform(gt) == CE_None && ds->GetSpatialRef()) {
            auto crs = QgsCoordinateReferenceSystem::fromWkt(QString::fromUtf8(ds->GetProjectionRef()));
            auto pt = [&](double x, double y) {
                return QgsPointXY(gt[0] + gt[1] * x + gt[2] * y, gt[3] + gt[4] * x + gt[5] * y);
            };
            double x = roi[0].toDouble(), y = roi[1].toDouble(), u = x + roi[2].toDouble(),
                   v = y + roi[3].toDouble();
            if (!losFrame)
                losFrame = new QgsRubberBand(mMapCanvasWidget->mapCanvas(), Qgis::GeometryType::Line);
            losFrame->setColor(QColor("#ffad00"));
            losFrame->setWidth(2);
            QgsMultiPolylineXY lines76;
            for (auto region : doc["referenceRegionsXYWH0"].toArray()) {
                auto a = region.toArray();
                if (a.size() != 4)
                    continue;
                double l = a[0].toDouble(), t = a[1].toDouble(), r = l + a[2].toDouble(),
                       b = t + a[3].toDouble();
                lines76.append(QgsPolylineXY{pt(l, t), pt(r, t), pt(r, b), pt(l, b), pt(l, t)});
            }
            if (lines76.isEmpty())
                lines76.append(QgsPolylineXY{pt(x, y), pt(u, y), pt(u, v), pt(x, v), pt(x, y)});
            losFrame->setToGeometry(QgsGeometry::fromMultiPolylineXY(lines76), crs);
            losFrame->show();
        }
    }
}

bool MainWindow::showBurstFrames(const QDir& dir, const QString& stem, bool hadFrames)
{
    auto canvas = mMapCanvasWidget->mapCanvas();
    auto features = stage::read(dir.filePath("burst_footprints.geojson"))["features"].toArray();
    QgsRectangle extent;
    bool first = true;
    auto crs = QgsCoordinateReferenceSystem::fromEpsgId(4326);
    auto dest = canvas->mapSettings().destinationCrs();
    if (!dest.isValid() && mAppController) {
        mAppController->followProject();
        dest = canvas->mapSettings().destinationCrs();
    }
    if (!dest.isValid())
        return false;
    for (auto feature : features) {
        auto f = feature.toObject();
        auto base = f["properties"].toObject()["name"].toString();
        auto coords = f["geometry"].toObject()["coordinates"].toArray();
        if (coords.isEmpty() || base != QFileInfo(base).fileName())
            continue;
        QgsPolylineXY ring;
        for (auto pair : coords.first().toArray()) {
            auto a = pair.toArray();
            if (a.size() == 2 && a[0].isDouble() && a[1].isDouble())
                ring << QgsPointXY(a[0].toDouble(), a[1].toDouble());
        }
        if (ring.size() < 4)
            continue;
        auto geom = QgsGeometry::fromPolygonXY({ring});
        try {
            geom.transform(QgsCoordinateTransform(crs, dest, QgsProject::instance()));
        } catch (const QgsCsException&) {
            continue;
        }
        auto frame = new QgsRubberBand(canvas, Qgis::GeometryType::Polygon);
        frame->setStrokeColor(base == stem ? QColor("#e17300") : QColor("#1477aa"));
        frame->setFillColor(base == stem ? QColor(255, 164, 33, 80) : QColor(36, 151, 203, 35));
        frame->setWidth(2);
        frame->setToGeometry(geom, dest);
        frame->show();
        burstFrames << frame;
        burstFiles << dir.filePath(base + "_amplitude.tif");
        if (first) {
            extent = geom.boundingBox();
            first = false;
        } else
            extent.combineExtentWith(geom.boundingBox());
    }
    if (!first && (!hadFrames || !canvas->extent().intersects(extent))) {
        extent.scale(1.15);
        canvas->setExtent(extent);
        canvas->refresh();
    }
    return true;
}
