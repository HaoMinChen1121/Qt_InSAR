#include "io/SAFE/SlcAnnotationReader.h"

#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QDateTime>
#include <QRegularExpression>
#include <QBuffer>

#include <cpl_vsi.h>
#include <gdal_priv.h>

// ═══════════════════════════════════════════════════════════
//  第3层：辅助加载
// ═══════════════════════════════════════════════════════════

// Called on the processingInformation start tag, leaves the reader on its end tag.
static void readProcessingBlock(QXmlStreamReader& xml,SlcAnnotation& ann)
{
    auto& p=ann.processing;
    while(xml.readNextStartElement()){
        auto name=xml.name().toString();
        if(name=="swathProcParamsList"){
            while(xml.readNextStartElement()){
                if(xml.name()!="swathProcParams"){xml.skipCurrentElement();continue;}
                SwathProcessing w;
                while(xml.readNextStartElement()){
                    const bool range=xml.name()=="rangeProcessing";
                    if(xml.name()=="swath"){w.swath=xml.readElementText();continue;}
                    if(!range&&xml.name()!="azimuthProcessing"){xml.skipCurrentElement();continue;}
                    while(xml.readNextStartElement()){
                        auto k=xml.name().toString();
                        auto v=xml.readElementText(QXmlStreamReader::SkipChildElements);
                        if(k=="windowType")(range?w.rangeWindow:w.azWindow)=v;
                        if(k=="windowCoefficient")(range?w.rangeCoefficient:w.azCoefficient)=v.toDouble();
                        if(k=="processingBandwidth")(range?w.rangeHz:w.azHz)=v.toDouble();
                        if(k=="numberOfLooks")(range?w.rangeLooks:w.azLooks)=v.toInt();
                    }
                }
                p.swaths.append(w);
            }
        }else{
            auto value=xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            if(name=="thermalNoiseCorrectionPerformed")p.thermalFlag=value;
            if(name=="srgrConversionApplied")p.srgrFlag=value;
            if(name=="orbitSource")p.orbitSource=value;
            if(name=="attitudeSource")p.attitudeSource=value;
            if(name=="ellipsoidSemiMajorAxis")ann.ellipsoidSemiMajor=value.toDouble();
            if(name=="ellipsoidSemiMinorAxis")ann.ellipsoidSemiMinor=value.toDouble();
        }
    }
    p.srgrApplied=p.srgrFlag=="true"||p.srgrFlag=="1";
    p.thermalNoiseCorrection=p.thermalFlag=="true"||p.thermalFlag=="1";
    if(p.swaths.size()==1){
        const auto& w=p.swaths.first();
        p.rangeBandwidth=w.rangeHz;p.azimuthBandwidth=w.azHz;
        p.numberOfLooks=w.rangeLooks;p.windowType=w.rangeWindow;p.windowCoefficient=w.rangeCoefficient;
    }
}

ProcessingConsistency SlcAnnotationReader::readProcessingConsistency()
{
    SlcAnnotation a;
    if(mXml){reset();if(seekToElement("processingInformation"))readProcessingBlock(*mXml,a);}
    return a.processing;
}

void SlcAnnotationReader::readEllipsoidParams(double& semiMajor, double& semiMinor)
{
    semiMajor = 0.0; semiMinor = 0.0;
    if (!mXml) return;

    reset();
    if (seekToElement("ellipsoidSemiMajorAxis"))
        semiMajor = readElementText().toDouble();
    reset();
    if (seekToElement("ellipsoidSemiMinorAxis"))
        semiMinor = readElementText().toDouble();
}

QVector<AttitudeData> SlcAnnotationReader::readAttitudeList()
{
    reset();
    return readAttitudeListNoReset();
}

QVector<AttitudeData> SlcAnnotationReader::readAttitudeListNoReset()
{
    QVector<AttitudeData> result;
    if (!mXml) return result;
    if (!seekToElement("attitudeList")) return result;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "attitudeList")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "attitude") {
            AttitudeData ad;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "attitude")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    QString v = readElementText();
                    if (n == "time")       ad.time = parseIso8601(v);
                    else if (n == "frame")   ad.frame = v;
                    else if (n == "q0")      ad.q0 = v.toDouble();
                    else if (n == "q1")      ad.q1 = v.toDouble();
                    else if (n == "q2")      ad.q2 = v.toDouble();
                    else if (n == "q3")      ad.q3 = v.toDouble();
                    else if (n == "wx")      ad.wx = v.toDouble();
                    else if (n == "wy")      ad.wy = v.toDouble();
                    else if (n == "wz")      ad.wz = v.toDouble();
                    else if (n == "roll")    ad.roll = v.toDouble();
                    else if (n == "pitch")   ad.pitch = v.toDouble();
                    else if (n == "yaw")     ad.yaw = v.toDouble();
                }
            }
            result.append(ad);
        }
    }
    return result;
}

QualityInfo SlcAnnotationReader::readQualityInfo()
{
    QualityInfo qi;
    if (!mXml) return qi;

    reset();
    if (seekToElement("productQualityIndex"))
        qi.productQualityIndex = readElementText().toDouble();

    // downlinkQuality flags
    reset();
    qi.inputDataMeanOutsideNominalRange = seekToElement("inputDataMeanOutsideNominalRangeFlag")
        && readElementText() == "true";
    reset();
    qi.inputDataStDevOutsideNominalRange = seekToElement("inputDataStDevOutsideNominalRangeFlag")
        && readElementText() == "true";
    reset();
    qi.downlinkGapsSignificant = seekToElement("downlinkGapsInInputDataSignificantFlag")
        && readElementText() == "true";
    reset();
    qi.downlinkMissingSignificant = seekToElement("downlinkMissingLinesSignificantFlag")
        && readElementText() == "true";
    reset();
    qi.instrumentGapsSignificant = seekToElement("instrumentGapsInInputDataSignificantFlag")
        && readElementText() == "true";
    reset();
    qi.instrumentMissingSignificant = seekToElement("instrumentMissingLinesSignificantFlag")
        && readElementText() == "true";

    // doppler quality
    reset();
    qi.dopplerCentroidUncertain = seekToElement("dopplerCentroidUncertainFlag")
        && readElementText() == "true";

    // rawDataAnalysis quality
    reset();
    qi.iBiasSignificant = seekToElement("iBiasSignificanceFlag")
        && readElementText() == "true";
    reset();
    qi.qBiasSignificant = seekToElement("qBiasSignificanceFlag")
        && readElementText() == "true";
    reset();
    qi.iqGainSignificant = seekToElement("iqGainSignificanceFlag")
        && readElementText() == "true";
    reset();
    qi.iqQuadratureSignificant = seekToElement("iqQuadratureDepartureSignificanceFlag")
        && readElementText() == "true";

    return qi;
}

ImageStatistics SlcAnnotationReader::readImageStatistics()
{
    ImageStatistics s;
    if (!mXml) return s;

    reset();
    if (!seekToElement("imageStatistics")) return s;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "imageStatistics")) {
        mXml->readNext();
        if (mXml->isStartElement()) {
            QStringRef n = mXml->name();
            if (n == "outputDataMean") {
                while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "outputDataMean")) {
                    mXml->readNext();
                    if (mXml->isStartElement()) {
                        if (mXml->name() == "re") s.outputDataMeanRe = readElementText().toDouble();
                        else if (mXml->name() == "im") s.outputDataMeanIm = readElementText().toDouble();
                    }
                }
            } else if (n == "outputDataStdDev") {
                while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "outputDataStdDev")) {
                    mXml->readNext();
                    if (mXml->isStartElement()) {
                        if (mXml->name() == "re") s.outputDataStdDevRe = readElementText().toDouble();
                        else if (mXml->name() == "im") s.outputDataStdDevIm = readElementText().toDouble();
                    }
                }
            }
        }
    }

    // 读取 outlier flag (imageStatistics 的兄弟元素)
    reset();
    s.outputDataMeanOutsideNominalRangeFlag =
        seekToElement("outputDataMeanOutsideNominalRangeFlag")
        && readElementText() == "true";

    return s;
}

QString SlcAnnotationReader::readPixelValue()
{
    if (!mXml) return QString();
    reset();
    if (seekToElement("pixelValue")) return readElementText();
    return QString();
}

QString SlcAnnotationReader::readOutputPixels()
{
    if (!mXml) return QString();
    reset();
    if (seekToElement("outputPixels")) return readElementText();
    return QString();
}

double SlcAnnotationReader::readAzimuthTimeInterval()
{
    if (!mXml) return 0.0;
    reset();
    if (seekToElement("azimuthTimeInterval")) return readElementText().toDouble();
    return 0.0;
}

// ═══════════════════════════════════════════════════════════
//  一次性全读
// ═══════════════════════════════════════════════════════════

SlcAnnotation SlcAnnotationReader::readAll()
{
    SlcAnnotation ann;
    if (!mXml) return ann;

    qDebug() << "[SlcReader] readAll start";
    reset(); // 仅此一次

    // ═══ 顺序1: adsHeader → identity ═══
    qDebug() << "[SlcReader]   section 1: adsHeader";
    if (seekToElement(QStringLiteral("adsHeader"))) {
        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "adsHeader")) {
            mXml->readNext();
            if (mXml->isStartElement()) {
                QStringRef n = mXml->name();
                QString v = readElementText();
                if (n == "missionId")            ann.identity.missionId = v;
                else if (n == "productType")      ann.identity.productType = v;
                else if (n == "polarisation")     ann.identity.polarization = v;
                else if (n == "mode")             ann.identity.mode = v;
                else if (n == "swath")            ann.identity.swath = v;
                else if (n == "startTime")        ann.identity.startTime = parseIso8601(v);
                else if (n == "stopTime")         ann.identity.stopTime  = parseIso8601(v);
                else if (n == "absoluteOrbitNumber") ann.identity.absoluteOrbitNumber = v.toInt();
                else if (n == "missionDataTakeId")   ann.identity.missionDataTakeId = v;
            }
        }
    }

    // ═══ 顺序2: qualityInformation → quality ═══
    qDebug() << "[SlcReader]   section 2: qualityInformation";
    if (seekToElement(QStringLiteral("qualityInformation"))) {
        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "qualityInformation")) {
            mXml->readNext();
            if (mXml->isStartElement()) {
                QStringRef n = mXml->name();
                if (n == "productQualityIndex")
                    ann.quality.productQualityIndex = readElementText().toDouble();
                else if (n == "inputDataMeanOutsideNominalRangeFlag")
                    ann.quality.inputDataMeanOutsideNominalRange = (readElementText() == "true");
                else if (n == "inputDataStDevOutsideNominalRangeFlag")
                    ann.quality.inputDataStDevOutsideNominalRange = (readElementText() == "true");
                else if (n == "downlinkGapsInInputDataSignificantFlag")
                    ann.quality.downlinkGapsSignificant = (readElementText() == "true");
                else if (n == "downlinkMissingLinesSignificantFlag")
                    ann.quality.downlinkMissingSignificant = (readElementText() == "true");
                else if (n == "instrumentGapsInInputDataSignificantFlag")
                    ann.quality.instrumentGapsSignificant = (readElementText() == "true");
                else if (n == "instrumentMissingLinesSignificantFlag")
                    ann.quality.instrumentMissingSignificant = (readElementText() == "true");
                else if (n == "dopplerCentroidUncertainFlag")
                    ann.quality.dopplerCentroidUncertain = (readElementText() == "true");
                else if (n == "iBiasSignificanceFlag")
                    ann.quality.iBiasSignificant = (readElementText() == "true");
                else if (n == "qBiasSignificanceFlag")
                    ann.quality.qBiasSignificant = (readElementText() == "true");
                else if (n == "iqGainSignificanceFlag")
                    ann.quality.iqGainSignificant = (readElementText() == "true");
                else if (n == "iqQuadratureDepartureSignificanceFlag")
                    ann.quality.iqQuadratureSignificant = (readElementText() == "true");
            }
        }
    }

    qDebug() << "[SlcReader]   section 3: generalAnnotation";
    // ═══ 顺序3: generalAnnotation → pass, sensor params, orbits, attitude, FM rates ═══
    if (seekToElement(QStringLiteral("generalAnnotation"))) {
        qDebug() << "[SlcReader]     genAnn found";
        // 3a: productInformation → pass, radarFrequency, rangeSamplingRate, azimuthSteeringRate
        if (seekToElement(QStringLiteral("productInformation"))) {
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "productInformation")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    QString v = readElementText();
                    if (n == "pass") {
                        ann.identity.passDirection = v;
                    } else if (n == "radarFrequency") {
                        ann.radarFrequency = v.toDouble();
                    } else if (n == "rangeSamplingRate") {
                        ann.rangeSamplingRate = v.toDouble();
                    } else if (n == "azimuthSteeringRate") {
                        ann.azimuthSteeringRate = v.toDouble();
                    }
                }
            }
        }
        // 3b: orbitList
        ann.orbitList = readOrbitVectorsNoReset();
        // 3c: attitudeList
        ann.attitudeList = readAttitudeListNoReset();
        // 3d: azimuthFmRateList
        ann.azimuthFmRates = readAzimuthFmRatesNoReset();
    }

    qDebug() << "[SlcReader]   section 4: imageAnnotation";
    // ═══ 顺序4: imageAnnotation → image params + processing + ellipsoid + stats ═══
    if (seekToElement(QStringLiteral("imageAnnotation"))) {
        // 4a: imageInformation
        qDebug() << "[SlcReader]     4a: seeking imageInformation...";
        if (seekToElement(QStringLiteral("imageInformation"))) {
            qDebug() << "[SlcReader]     4a: imageInformation found, entering loop";
            int loopCount = 0;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "imageInformation") && !mXml->hasError()) {
                mXml->readNext();
                if (++loopCount % 500 == 0)
                    qDebug() << "[SlcReader]     4a: loopCount=" << loopCount << "line=" << mXml->lineNumber();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    if (n == "slantRangeTime")           ann.slantRangeTime = readElementText().toDouble();
                    else if (n == "pixelValue")           ann.pixelValue = readElementText();
                    else if (n == "outputPixels")         ann.outputPixels = readElementText();
                    else if (n == "azimuthTimeInterval")  ann.azimuthTimeInterval = readElementText().toDouble();
                    else if (n == "azimuthFrequency")     ann.azimuthFrequency = readElementText().toDouble();
                    else if (n == "rangePixelSpacing")    ann.rangePixelSpacing = readElementText().toDouble();
                    else if (n == "azimuthPixelSpacing")  ann.azimuthPixelSpacing = readElementText().toDouble();
                    else if (n == "incidenceAngleMidSwath") ann.incidenceAngleMidSwath = readElementText().toDouble();
                    else if (n == "numberOfSamples")      ann.numberOfSamples = readElementText().toInt();
                    else if (n == "numberOfLines")        ann.numberOfLines = readElementText().toInt();
                    else if (n == "zeroDopMinusAcqTime")  ann.zeroDopMinusAcqTime = readElementText().toDouble();
                    else if (n == "imageStatistics") {
                        qDebug() << "[SlcReader]     4a: imageStatistics found";
                        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "imageStatistics")) {
                            mXml->readNext();
                            if (mXml->isStartElement()) {
                                QStringRef sn = mXml->name();
                                if (sn == "outputDataMean") {
                                    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "outputDataMean")) {
                                        mXml->readNext();
                                        if (mXml->isStartElement()) {
                                            if (mXml->name() == "re") ann.stats.outputDataMeanRe = readElementText().toDouble();
                                            else if (mXml->name() == "im") ann.stats.outputDataMeanIm = readElementText().toDouble();
                                        }
                                    }
                                } else if (sn == "outputDataStdDev") {
                                    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "outputDataStdDev")) {
                                        mXml->readNext();
                                        if (mXml->isStartElement()) {
                                            if (mXml->name() == "re") ann.stats.outputDataStdDevRe = readElementText().toDouble();
                                            else if (mXml->name() == "im") ann.stats.outputDataStdDevIm = readElementText().toDouble();
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            qDebug() << "[SlcReader]     4a: imageInformation done, loopCount=" << loopCount;
        }
        if(seekToElement("processingInformation"))readProcessingBlock(*mXml,ann);
    }

    qDebug() << "[SlcReader]   section 5: dopplerCentroid";
    ann.dopplerEstimates = readDopplerCentroidNoReset();
    qDebug() << "[SlcReader]   doppler done, estimates=" << ann.dopplerEstimates.size()
             << "reader atEnd=" << mXml->atEnd() << "hasError=" << mXml->hasError();

    // ═══ 顺序6: swathTiming → linesPerBurst, samplesPerBurst, burstList ═══
    qDebug() << "[SlcReader]   section 6: swathTiming";
    bool foundSwath = seekToElement(QStringLiteral("swathTiming"));
    qDebug() << "[SlcReader]     seekToElement(swathTiming) =" << foundSwath
             << "atEnd=" << mXml->atEnd() << "hasError=" << mXml->hasError();
    if (foundSwath) {
        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "swathTiming") && !mXml->atEnd()) {
            mXml->readNext();
            if (mXml->isStartElement()) {
                QStringRef n = mXml->name();
                if (n == "linesPerBurst") {
                    ann.linesPerBurst = readElementText().toInt();
                } else if (n == "samplesPerBurst") {
                    ann.samplesPerBurst = readElementText().toInt();
                } else if (n == "burstList") {
                    ann.burstList = readBurstTimingNoReset();
                }
            }
        }
    }

    // ═══ 顺序7: geolocationGrid → geolocationGridPointList ═══
    qDebug() << "[SlcReader]   section 7: geolocationGrid";
    ann.geolocationGrid = readGeolocationGridNoReset();
    qDebug() << "[SlcReader]     grid points=" << ann.geolocationGrid.size();

    qDebug() << "[SlcReader]   readAll done, swath=" << ann.identity.swath
             << "bursts=" << ann.burstList.size() << "grid=" << ann.geolocationGrid.size();
    if(mXml->hasError())return {};
    return ann;
}
