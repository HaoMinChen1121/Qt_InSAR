#ifndef LAYERPANEL_H
#define LAYERPANEL_H

#include <QWidget>

namespace terrain {struct TerrainProductNode;}
class QTreeWidget;
class QTreeWidgetItem;
class QToolBar;
class QSlider;
class QLabel;
struct SarProductModel;
namespace backscatter {struct Product;}

class LayerPanel : public QWidget
{
    Q_OBJECT
public:
    void addBackscatter(const backscatter::Product&,int index=0);
    void addSarBand(const QString& id,const SarProductModel& model,const QString& path,bool visible);
    void focusBurst(QString path);
    void registerRadar(QString product,QStringList paths,bool activate);

    explicit LayerPanel(QWidget* parent = nullptr);

    bool canAttachTerrain(const QString& id)const;
    bool hasTerrainProduct(const QString& id)const;
    void attachTerrainProduct(const terrain::TerrainProductNode& product);
    void setTerrainCaption(const QString& id,const QString& caption,const QString& path);
    void focusTerrain(const QString& id,const QString& kind);
    QStringList orderedLayerIds() const;

signals:
    void backscatterSelected(QString manifest,int index);
    void backscatterFocus();
    void backscatterRemoved(QString manifest);
    void backscatterQuick(QString manifest);
    void radarSelected(QString path);
    void radarRemoved();
    void radarActivated();

    void layerAddRequested(const QStringList& files);
    void layerRemoveRequested(const QStringList& ids);
    void layerVisibilityChanged(const QString& id, bool visible);
    void layerOrderChanged(const QStringList& orderedIds);
    void zoomToLayerRequested(const QString& id);
    void matchProductCrs(const QString& id,bool zoom);
    void inspectProductUtm(const QString& id);
    void exportElevation(const QString& id);
    void configureElevation(const QString& id);
    void layerSelectionChanged(const QString& id);
    void opacityChanged(const QString& id, double opacity);
    void fullExtentRequested();

public slots:
    void activateMap(const QString& id);
    void compareMaps(bool restore=false);
    void soloBand(QTreeWidgetItem* band);
    void onLayerLoaded(const QString& id, const QString& name, const QString& type,
                       const QString& groupName = QString(), bool visible=true);
    void onLayerRemoved(const QString& id);
    void onLayerError(const QString& errorMsg);
    void onAddLayer();

private:
    QTreeWidgetItem* ensureGroup(const QString& groupName);

private slots:
    void onRemoveLayer();
    void onMoveUp();
    void onMoveDown();
    void onZoomToLayer();
    void onItemChanged(QTreeWidgetItem* item, int column);
    void onItemSelectionChanged();
    void onContextMenu(const QPoint& pos);

private:
    void setupUI();
    QTreeWidget* mTree;
    QToolBar*    mToolbar;
    QSlider*     mOpacitySlider = nullptr;
    QLabel*      mOpacityLabel  = nullptr;
};

#endif // LAYERPANEL_H
