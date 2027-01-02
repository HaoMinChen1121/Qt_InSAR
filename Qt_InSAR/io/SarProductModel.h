#pragma once
#include "io/ISarProduct.h"
#include "renderers/SarRasterSource.h"
#include <QFileInfo>
#include <QJsonObject>

// Read-only presentation snapshot. Never reorder the descriptors used by registration.
struct SarProductModel {
    QString source;
    SarSensorInfo sensor;
    QList<SarBandDescriptor> bands;
    sarDisplay::BandCollection displayBands() const {
        sarDisplay::BandCollection result;
        if(type()!="SLC"&&type()!="GRD")return result;
        for(const auto& b:bands){
            result.bands.append(sarDisplay::BandDescriptor{b.rasterPath,b.polarization,b.subSwath,b.rasterSize,
                b.isComplex||type()=="SLC"?sarDisplay::Quantity::Amplitude:sarDisplay::Quantity::DN});
        }
        return result;
    }
    bool sentinel() const {
        return sensor.sensorType=="Sentinel-1" || sensor.missionId.startsWith("S1");
    }
    QString type() const {return sarProductTypeToString(sensor.productType);}
    QString level() const {
        if(!sensor.processingLevel.isEmpty())return sensor.processingLevel;
        return sentinel()&&(type()=="SLC"||type()=="GRD")?"L1（按产品类型）":"";
    }
    QString caption() const {
        auto mission=sensor.missionId.isEmpty()?sensor.sensorType:sensor.missionId;
        auto kind=type();
        if(sentinel()&&kind=="GRD"&&QFileInfo(source).fileName().contains("_GRDH_"))kind="GRDH";
        return QString("%1 %2 %3 · %4 · R%5").arg(mission,sensor.acquisitionMode,kind,
            sensor.acquisitionStart.toString("yyyyMMdd"),sensor.relativeOrbit>0?QString::number(sensor.relativeOrbit):"?");
    }
    const SarBandDescriptor* find(const QString& path) const {
        for(const auto& b:bands)if(b.rasterPath==path)return &b;
        return nullptr;
    }
    bool matches(const SarBandDescriptor& b,const QJsonObject& row) const {
        return row["type"].toString()==type()
            && row["key"].toString().section('/',0,1)==b.subSwath+"/"+b.polarization
            && QFileInfo(row["file"].toString()).completeBaseName().compare(
                QFileInfo(b.rasterPath).completeBaseName(),Qt::CaseInsensitive)==0
            && (sensor.absoluteOrbit<=0||row["orbit"].toString().toInt()==sensor.absoluteOrbit)
            && (sensor.missionId.isEmpty()||sensor.missionId==row["mission"].toString());
    }
};
