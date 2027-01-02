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
//  构造/析构
// ═══════════════════════════════════════════════════════════

SlcAnnotationReader::~SlcAnnotationReader() { close(); }

void SlcAnnotationReader::close()
{
    if (mXml) { delete mXml; mXml = nullptr; }
    if (mFile) { delete mFile; mFile = nullptr; }
    mDevice = nullptr;
    mData.clear();
    mFilePath.clear();
}

// ═══════════════════════════════════════════════════════════
//  打开
// ═══════════════════════════════════════════════════════════

bool SlcAnnotationReader::open(const QString& filePath)
{
    close();

    // 对于 /vsizip/ 等 VSI 路径, 先用 VSI 读取到内存
    if (filePath.startsWith("/vsi", Qt::CaseInsensitive)) {
        VSILFILE* fp = VSIFOpenExL(filePath.toUtf8().constData(), "rb", TRUE);
        if (!fp) return false;
        VSIStatBufL st;
        mData.resize(1048576); // 默认 1MB
        if (VSIStatExL(filePath.toUtf8().constData(), &st, VSI_STAT_SIZE_FLAG) == 0
            && st.st_size > 0)
            mData.resize(static_cast<int>(st.st_size));
        vsi_l_offset n = VSIFReadL(mData.data(), 1, mData.size(), fp);
        VSIFCloseL(fp);
        if (n == 0) return false;
        mData.resize(static_cast<int>(n));
        return openFromData(mData);
    }

    // 本地文件
    QFile* f = new QFile(filePath);
    if (!f->open(QIODevice::ReadOnly | QIODevice::Text)) {
        delete f;
        return false;
    }
    mFile   = f;
    mDevice = f;
    mXml    = new QXmlStreamReader(mDevice);
    mFilePath = filePath;
    return true;
}

bool SlcAnnotationReader::openFromData(const QByteArray& data)
{
    close();
    mData = data;
    auto* buf = new QBuffer(&mData);
    buf->open(QIODevice::ReadOnly);
    mDevice = buf;
    mXml    = new QXmlStreamReader(mDevice);
    return true;
}

void SlcAnnotationReader::reset()
{
    if (!mXml) return;
    // QXmlStreamReader 不支持 seek; 重新创建
    delete mXml;
    mXml = nullptr;
    if (mFile) {
        mFile->seek(0);
        mXml = new QXmlStreamReader(mFile);
    } else if (!mData.isEmpty()) {
        // 先释放旧的 QBuffer (避免 readAll 多次 reset 泄漏)
        if (mDevice && mDevice != mFile) { delete mDevice; mDevice = nullptr; }
        auto* buf = new QBuffer(&mData);
        buf->open(QIODevice::ReadOnly);
        mDevice = buf;
        mXml    = new QXmlStreamReader(mDevice);
    }
}

// ═══════════════════════════════════════════════════════════
//  流式辅助
// ═══════════════════════════════════════════════════════════

bool SlcAnnotationReader::seekToElement(const QString& elementName)
{
    if (!mXml) return false;
    while (!mXml->atEnd() && !mXml->hasError()) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == elementName)
            return true;
    }
    if (mXml->hasError())
        qWarning() << "[SlcReader] XML error seeking" << elementName
                   << ":" << mXml->errorString() << "at line" << mXml->lineNumber();
    return false;
}

QString SlcAnnotationReader::readElementText()
{
    if (!mXml || !mXml->isStartElement()) return QString();
    return mXml->readElementText().trimmed();
}

void SlcAnnotationReader::skipSubtree()
{
    if (!mXml || !mXml->isStartElement()) return;
    int depth = 1;
    while (depth > 0 && !mXml->atEnd()) {
        mXml->readNext();
        if (mXml->isStartElement()) ++depth;
        else if (mXml->isEndElement()) --depth;
    }
}

QVector<double> SlcAnnotationReader::parsePolynomial(const QString& text)
{
    QVector<double> coeffs;
    const auto parts = text.split(' ', Qt::SkipEmptyParts);
    for (const auto& p : parts) {
        bool ok = false;
        double v = p.toDouble(&ok);
        if (ok) coeffs.append(v);
    }
    return coeffs;
}

static int fractionalUs(const QString& s) {
    int usec=0;
    for(int i=20;i<26;++i)
        usec=usec*10+(i<s.size() && s.at(19)=='.' && s.at(i).isDigit() ? s.at(i).digitValue() : 0);
    return usec;
}

QDateTime SlcAnnotationReader::parseIso8601(const QString& s)
{
    auto dt=QDateTime::fromString(s.left(19),"yyyy-MM-ddTHH:mm:ss");
    dt.setTimeSpec(Qt::UTC);
    return dt.addMSecs(fractionalUs(s)/1000);
}

// ═══════════════════════════════════════════════════════════
//  第1层：快速扫描
// ═══════════════════════════════════════════════════════════

ProductIdentity SlcAnnotationReader::readIdentity()
{
    ProductIdentity id;
    if (!mXml) return id;

    reset();
    if (!seekToElement("adsHeader")) return id;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "adsHeader")) {
        mXml->readNext();
        if (mXml->isStartElement()) {
            QStringRef n = mXml->name();
            if (n == "missionId")            id.missionId = readElementText();
            else if (n == "productType")      id.productType = readElementText();
            else if (n == "polarisation")     id.polarization = readElementText();
            else if (n == "mode")             id.mode = readElementText();
            else if (n == "swath")            id.swath = readElementText();
            else if (n == "startTime")        id.startTime = parseIso8601(readElementText());
            else if (n == "stopTime")         id.stopTime  = parseIso8601(readElementText());
            else if (n == "absoluteOrbitNumber") id.absoluteOrbitNumber = readElementText().toInt();
            else if (n == "missionDataTakeId")   id.missionDataTakeId = readElementText();
        }
    }
    return id;
}

QString SlcAnnotationReader::readPassDirection()
{
    if (!mXml) return QString();

    reset();
    // 定位到 generalAnnotation → productInformation → pass
    if (!seekToElement("generalAnnotation")) return QString();

    // 先进入 productInformation (pass 的正确父元素)
    if (!seekToElement("productInformation")) return QString();

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "productInformation")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "pass")
            return readElementText();
    }
    return QString();
}

// ═══════════════════════════════════════════════════════════
//  第2层：核心加载
// ═══════════════════════════════════════════════════════════

QVector<OrbitVector> SlcAnnotationReader::readOrbitVectors()
{
    reset();
    return readOrbitVectorsNoReset();
}

QVector<OrbitVector> SlcAnnotationReader::readOrbitVectorsNoReset()
{
    QVector<OrbitVector> result;
    if (!mXml) return result;

    // 定位到 orbitList
    while (seekToElement("orbitList")) {
        QXmlStreamAttributes attrs = mXml->attributes();
        int expected = attrs.value("count").toInt();

        QDateTime refTime; int refUs=0;
        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "orbitList")) {
            mXml->readNext();
            if (mXml->isStartElement() && mXml->name() == "orbit") {
                OrbitVector ov;
                while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "orbit")) {
                    mXml->readNext();
                    if (mXml->isStartElement()) {
                        QStringRef n = mXml->name();
                        if (n == "time") {
                            const auto raw=readElementText();
                            ov.utcTime=parseIso8601(raw);
                            ov.subMsUs=fractionalUs(raw)%1000;
                            if (!refTime.isValid()) { refTime=ov.utcTime; refUs=ov.subMsUs; }
                            ov.relativeTime=refTime.msecsTo(ov.utcTime)*0.001+(ov.subMsUs-refUs)*1e-6;
                        } else if (n == "frame") {
                            ov.frame = readElementText();
                        } else if (n == "position") {
                            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "position")) {
                                mXml->readNext();
                                if (mXml->isStartElement()) {
                                    QStringRef cn = mXml->name();
                                    double v = readElementText().toDouble();
                                    if (cn == "x") ov.posX = v;
                                    else if (cn == "y") ov.posY = v;
                                    else if (cn == "z") ov.posZ = v;
                                }
                            }
                        } else if (n == "velocity") {
                            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "velocity")) {
                                mXml->readNext();
                                if (mXml->isStartElement()) {
                                    QStringRef cn = mXml->name();
                                    double v = readElementText().toDouble();
                                    if (cn == "x") ov.velX = v;
                                    else if (cn == "y") ov.velY = v;
                                    else if (cn == "z") ov.velZ = v;
                                }
                            }
                        }
                    }
                }
                result.append(ov);
            }
        }

        // 验证计数
        if (expected > 0 && result.size() != expected)
            qWarning() << "[SlcReader] orbitList count mismatch: expected" << expected
                       << "got" << result.size();

        // 只解析第一个 orbitList (有多个子条带信息时只读第一个)
        break;
    }
    return result;
}

double SlcAnnotationReader::readRadarFrequency()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("radarFrequency")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readRangeSamplingRate()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("rangeSamplingRate")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readAzimuthSteeringRate()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("azimuthSteeringRate")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readSlantRangeTime()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("slantRangeTime")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readIncidenceAngleMidSwath()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("incidenceAngleMidSwath")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readAzimuthFrequency()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("azimuthFrequency")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readAzimuthPixelSpacing()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("azimuthPixelSpacing")) return 0.0;
    return readElementText().toDouble();
}

double SlcAnnotationReader::readZeroDopMinusAcqTime()
{
    if (!mXml) return 0.0;
    reset();
    if (!seekToElement("zeroDopMinusAcqTime")) return 0.0;
    return readElementText().toDouble();
}

int SlcAnnotationReader::readNumberOfSamples()
{
    if (!mXml) return 0;
    reset();
    if (!seekToElement("numberOfSamples")) return 0;
    return readElementText().toInt();
}

int SlcAnnotationReader::readNumberOfLines()
{
    if (!mXml) return 0;
    reset();
    if (!seekToElement("numberOfLines")) return 0;
    return readElementText().toInt();
}

int SlcAnnotationReader::readLinesPerBurst()
{
    if (!mXml) return 0;
    reset();
    if (!seekToElement("linesPerBurst")) return 0;
    return readElementText().toInt();
}

int SlcAnnotationReader::readSamplesPerBurst()
{
    if (!mXml) return 0;
    reset();
    if (!seekToElement("samplesPerBurst")) return 0;
    return readElementText().toInt();
}

QVector<BurstData> SlcAnnotationReader::readBurstTiming()
{
    reset();
    return readBurstTimingNoReset();
}

QVector<BurstData> SlcAnnotationReader::readBurstTimingNoReset()
{
    QVector<BurstData> result;
    if (!mXml) return result;
    // 如果 reader 已经在 burstList 开始标签上, 不要再 seek(会跨过去)
    if (!(mXml->isStartElement() && mXml->name() == QStringLiteral("burstList"))) {
        if (!seekToElement("burstList")) return result;
    }

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "burstList")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "burst") {
            BurstData bd;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "burst")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    if (n == "azimuthTime") {
                        const auto raw=readElementText();
                        bd.azimuthTime=parseIso8601(raw);
                        if(raw.size()>=26 && raw.at(25).isDigit()) bd.subMsUs=fractionalUs(raw)%1000;
                    }
                    else if (n == "azimuthAnxTime")
                        bd.azimuthAnxTime = readElementText().toDouble();
                    else if (n == "sensingTime")
                        {
                            const auto raw=readElementText();
                            bd.sensingTime=parseIso8601(raw);
                            if(raw.size()>=26 && raw.at(25).isDigit())
                                bd.sensingSubMsUs=fractionalUs(raw)%1000;
                        }
                    else if (n == "byteOffset")
                        bd.byteOffset = readElementText().toLongLong();
                    else if (n == "burstId") {
                        // <burstId absolute="139254617">21637</burstId>
                        auto attrs = mXml->attributes();
                        bd.burstIdAbsolute = attrs.value("absolute").toLongLong();
                        bd.burstIdRelative = readElementText().toInt();
                    } else if (n == "firstValidSample" || n == "lastValidSample") {
                        auto& values=n=="firstValidSample" ? bd.firstValidSample : bd.lastValidSample;
                        for(const auto& token:readElementText().simplified().split(' ')) {
                            bool ok=false;
                            int x=token.toInt(&ok);
                            values.append(ok ? x : -1);
                        }
                    }
                }
            }
            result.append(bd);
        }
    }
    return result;
}

QVector<GeolocationPoint> SlcAnnotationReader::readGeolocationGrid()
{
    reset();
    return readGeolocationGridNoReset();
}

QVector<GeolocationPoint> SlcAnnotationReader::readGeolocationGridNoReset()
{
    QVector<GeolocationPoint> result;
    if (!mXml) return result;
    if (!seekToElement("geolocationGridPointList")) return result;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "geolocationGridPointList")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "geolocationGridPoint") {
            GeolocationPoint gp;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "geolocationGridPoint")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    QString  v = readElementText();
                    if (n == "azimuthTime")         gp.azimuthTime = parseIso8601(v);
                    else if (n == "slantRangeTime")  gp.slantRangeTime = v.toDouble();
                    else if (n == "line")            gp.line  = v.toInt();
                    else if (n == "pixel")           gp.pixel = v.toInt();
                    else if (n == "latitude")        gp.latitude  = v.toDouble();
                    else if (n == "longitude")       gp.longitude = v.toDouble();
                    else if (n == "height")          gp.height = v.toDouble();
                    else if (n == "incidenceAngle")  gp.incidenceAngle = v.toDouble();
                    else if (n == "elevationAngle")  gp.elevationAngle = v.toDouble();
                }
            }
            result.append(gp);
        }
    }
    return result;
}

QVector<DopplerEstimate> SlcAnnotationReader::readDopplerCentroid()
{
    reset();
    return readDopplerCentroidNoReset();
}

QVector<DopplerEstimate> SlcAnnotationReader::readDopplerCentroidNoReset()
{
    QVector<DopplerEstimate> result;
    if (!mXml) return result;
    if (!seekToElement("dcEstimateList")) return result;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "dcEstimateList")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "dcEstimate") {
            DopplerEstimate de;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "dcEstimate")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    if (n == "azimuthTime") {
                        const auto raw=readElementText();
                        de.azimuthTime=parseIso8601(raw);
                        de.subMsUs=fractionalUs(raw)%1000;
                    } else if (n == "t0") {
                        de.t0 = readElementText().toDouble();
                    } else if (n == "geometryDcPolynomial") {
                        de.geometryDcPoly = parsePolynomial(readElementText());
                    } else if (n == "dataDcPolynomial") {
                        de.dataDcPoly = parsePolynomial(readElementText());
                    } else if (n == "dataDcRmsError") {
                        de.dataDcRmsError = readElementText().toDouble();
                    } else if (n == "dataDcRmsErrorAboveThreshold") {
                        de.rmsErrorAboveThreshold = (readElementText() == "true");
                    } else if (n == "fineDceList") {
                        while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "fineDceList")) {
                            mXml->readNext();
                            if (mXml->isStartElement() && mXml->name() == "fineDce") {
                                double srTime = 0.0, freq = 0.0;
                                while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "fineDce")) {
                                    mXml->readNext();
                                    if (mXml->isStartElement()) {
                                        QStringRef fn = mXml->name();
                                        double v = readElementText().toDouble();
                                        if (fn == "slantRangeTime") srTime = v;
                                        else if (fn == "frequency") freq = v;
                                    }
                                }
                                de.fineDce.append({srTime, freq});
                            }
                        }
                    }
                }
            }
            result.append(de);
        }
    }
    return result;
}

QVector<AzimuthFmRate> SlcAnnotationReader::readAzimuthFmRates()
{
    reset();
    return readAzimuthFmRatesNoReset();
}

QVector<AzimuthFmRate> SlcAnnotationReader::readAzimuthFmRatesNoReset()
{
    QVector<AzimuthFmRate> result;
    if (!mXml) return result;
    if (!seekToElement("azimuthFmRateList")) return result;

    while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "azimuthFmRateList")) {
        mXml->readNext();
        if (mXml->isStartElement() && mXml->name() == "azimuthFmRate") {
            AzimuthFmRate afr;
            while (!mXml->atEnd() && !(mXml->isEndElement() && mXml->name() == "azimuthFmRate")) {
                mXml->readNext();
                if (mXml->isStartElement()) {
                    QStringRef n = mXml->name();
                    if (n == "azimuthTime") {
                        const auto raw=readElementText();
                        afr.azimuthTime=parseIso8601(raw);
                        afr.subMsUs=fractionalUs(raw)%1000;
                    } else if (n == "t0")
                        afr.t0 = readElementText().toDouble();
                    else if (n == "azimuthFmRatePolynomial")
                        afr.polynomial = parsePolynomial(readElementText());
                }
            }
            result.append(afr);
        }
    }
    return result;
}
