#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>

namespace tops {
// Compare only measured seam means at matching burst boundaries. Missing
// coverage remains explicit. This diagnostic never changes a phase sample.
inline QJsonArray comparePolarizations(const QJsonArray& pairs) {
    QJsonArray result;
    for (auto v:pairs) for (auto h:pairs) {
        const auto vv=v.toObject(),vh=h.toObject();
        if (vv["polarization"]!="VV" || vh["polarization"]!="VH" ||
            vv["subSwath"]!=vh["subSwath"]) continue;
        const auto a=vv["postEsdSeams"].toArray(),b=vh["postEsdSeams"].toArray();
        QJsonArray checks,shared;
        for (int i=0;i<qMax(a.size(),b.size());++i) {
            const auto x=i<a.size() ? a.at(i).toObject() : QJsonObject{};
            const auto y=i<b.size() ? b.at(i).toObject() : QJsonObject{};
            QJsonObject row{{"seam",i+1},{"paired",false}};
            if (x["seam"].toInt()==i+1 && y["seam"].toInt()==i+1 &&
                x["meanRad"].isDouble() && y["meanRad"].isDouble()) {
                const double delta=std::remainder(x["meanRad"].toDouble()-y["meanRad"].toDouble(),6.283185307179586);
                row["paired"]=true;
                row["vvMinusVhRad"]=delta;
                if (i>0 && x["suspectBurst"].toInt()==i+1 && y["suspectBurst"].toInt()==i+1 &&
                    std::abs(delta)<0.1 && checks.last().toObject()["paired"].toBool() &&
                    std::abs(checks.last().toObject()["vvMinusVhRad"].toDouble())<0.1)
                    shared.append(i+1);
            }
            checks.append(row);
        }
        result.append(QJsonObject{{"subSwath",vv["subSwath"]},{"seams",checks},{"sharedSuspectBursts",shared}});
    }
    return result;
}
}
