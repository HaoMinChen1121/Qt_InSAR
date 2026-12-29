#pragma once
#include <QWidget>
#include "dataaccess/SarProductModel.h"
#include <QJsonArray>
class QTreeWidget;
class QLineEdit;
class QLabel;
class SarMetadataPanel : public QWidget {
    Q_OBJECT
public:
    explicit SarMetadataPanel(QWidget* parent=nullptr);
    void display(const SarProductModel&,QString raster,QString orbit,bool reload=false);
public slots:
    void setCanvasOrder(const QStringList& paths);
    void clearMetadata();
    void showOrbit(const QString&);
private:
    void render();
    void filter();
    QLabel* title;
    QTreeWidget* tree;
    QLineEdit* search;
    SarProductModel product;
    QString raster,orbit,status,ipf,beginUtc,endUtc;
    QStringList canvasOrder;
    void refreshTitle();
    QJsonArray rows;
    quint64 generation=0;
};
