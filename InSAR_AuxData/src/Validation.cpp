#include "auxdata/Orbit.h"
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <cmath>
namespace auxdata {
static QDateTime utc(QString s) {
    if (s.startsWith("UTC="))
        s.remove(0, 4);
    if (!s.endsWith('Z'))
        s += "Z";
    return QDateTime::fromString(s, Qt::ISODateWithMs);
}
bool Scene::valid() const {
    return QRegularExpression("^S1[A-D]$").match(mission).hasMatch() && start.isValid() &&
           stop.isValid() && start < stop && start.secsTo(stop) < 3600;
}
Scene readManifest(const QByteArray &data) {
    QXmlStreamReader x(data);
    Scene s;
    QString family, id, product;
    QStringList stack;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isEndElement()) {
            stack.removeLast();
            continue;
        }
        if (!x.isStartElement())
            continue;
        auto k = x.name().toString();
        if (stack.contains("platform") && k == "familyName" && !stack.contains("instrument"))
            family = x.readElementText().trimmed().toUpper();
        else if (stack.contains("platform") && k == "number")
            id = x.readElementText().trimmed();
        else if (k == "productType")
            product = x.readElementText().trimmed();
        else if (k == "mode")
            s.mode = x.readElementText().trimmed();
        else if (k == "relativeOrbitNumber" && s.relative.isEmpty())
            s.relative = x.readElementText().trimmed();
        else if (stack.contains("acquisitionPeriod") && k == "startTime")
            s.start = utc(x.readElementText().trimmed());
        else if (stack.contains("acquisitionPeriod") && k == "stopTime")
            s.stop = utc(x.readElementText().trimmed());
        else
            stack.append(k);
    }
    if (x.hasError() || family != "SENTINEL-1" || product != "SLC")
        return {};
    s.mission = "S1" + id;
    return s;
}
static QDateTime stamp(QString s) {
    return utc(s.mid(0, 4) + "-" + s.mid(4, 2) + "-" + s.mid(6, 5) + ":" + s.mid(11, 2) + ":" +
               s.mid(13, 2));
}
bool covers(const QString &file, const QString &type, const Request &r) {
    static const QRegularExpression re("^(S1[A-D])_OPER_AUX_(POEORB|RESORB)_OPOD_[0-9]{8}T[0-9]{6}_V([0-"
                                       "9]{8}T[0-9]{6})_([0-9]{8}T[0-9]{6})[.]EOF$");
    auto m = re.match(file);
    auto a = stamp(m.captured(3)), b = stamp(m.captured(4));
    return m.hasMatch() && m.captured(1) == r.scene.mission && m.captured(2) == type && a.isValid() &&
           b.isValid() && a <= r.scene.start.addSecs(-r.margin) && b >= r.scene.stop.addSecs(r.margin);
}
Result inspect(const QByteArray &data, const QString &file, const Request &r) {
    Result o;
    o.file = file;
    o.type = file.section('_', 3, 3);
    o.message = "EOF 文件名或时间范围不匹配";
    if (!covers(file, o.type, r))
        return o;
    QXmlStreamReader x(data);
    QMap<QString, QString> h;
    QDateTime first, prev;
    int expected = 0;
    const QStringList fields = {"X", "Y", "Z", "VX", "VY", "VZ"};
    o.message = "EOF 状态向量、单位或时间间隔异常";
    while (!x.atEnd()) {
        x.readNext();
        if (!x.isStartElement())
            continue;
        auto k = x.name().toString();
        if (k == "List_of_OSVs")
            expected = x.attributes().value("count").toInt();
        else if (k == "OSV") {
            QDateTime t;
            int mask = 0;
            double v[6] = {};
            bool nominal = false;
            while (x.readNextStartElement()) {
                QString key = x.name().toString(), unit = x.attributes().value("unit").toString(),
                        value = x.readElementText().trimmed();
                if (key == "UTC")
                    t = utc(value);
                if (key == "Quality")
                    nominal = value == "NOMINAL";
                int j = fields.indexOf(key);
                if (j >= 0) {
                    bool ok = false;
                    v[j] = value.toDouble(&ok);
                    if (!ok || !std::isfinite(v[j]) || unit != (j < 3 ? "m" : "m/s") || (mask & (1 << j)))
                        return o;
                    mask |= 1 << j;
                }
            }
            double rad = std::hypot(v[0], v[1], v[2]), speed = std::hypot(v[3], v[4], v[5]);
            // Quality flags elsewhere in a day-long file need not invalidate this scene.
            if (!nominal && t >= r.scene.start.addSecs(-qMax(80, r.margin + 10)) &&
                t <= r.scene.stop.addSecs(qMax(90, r.margin + 10))) {
                o.message = "插值时段存在降级轨道向量";
                return o;
            }
            if (!t.isValid() || mask != 63 || rad < 6800000 || rad > 7300000 || speed < 7000 ||
                speed > 8000 || (o.states && prev.msecsTo(t) != 10000))
                return o;
            if (!o.states)
                first = t;
            // Export the exact checked samples. Consumers never reopen the cache during a job.
            if (t >= r.scene.start.addSecs(-80) && t <= r.scene.stop.addSecs(90))
                o.arc.append(Sample{t, v[0], v[1], v[2], v[3], v[4], v[5]});
            prev = t;
            ++o.states;
        } else if (k == "Mission" || k == "File_Name" || k == "File_Type" || k == "Ref_Frame" ||
                   k == "Time_Reference" || k == "Validity_Start" || k == "Validity_Stop")
            h[k] = x.readElementText().trimmed();
    }
    o.begin = utc(h["Validity_Start"]);
    o.end = utc(h["Validity_Stop"]);
    o.message = "EOF 头、向量数量或实际覆盖不符";
    if (x.hasError() || h["File_Name"] + ".EOF" != file ||
        h["Mission"] != "Sentinel-" + r.scene.mission.mid(1) || h["File_Type"] != "AUX_" + o.type ||
        h["Ref_Frame"] != "EARTH_FIXED" || h["Time_Reference"] != "UTC" || !o.begin.isValid() ||
        !o.end.isValid() || o.begin != stamp(file.section('_', 6, 6).mid(1)) ||
        o.end != stamp(file.right(19).left(15)) || expected != o.states || o.states < 2 ||
        first > r.scene.start.addSecs(-r.margin) || prev < r.scene.stop.addSecs(r.margin))
        return o;
    o.sha256 = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    o.message = "轨道校验通过";
    o.success = true;
    return o;
}
} // namespace auxdata
