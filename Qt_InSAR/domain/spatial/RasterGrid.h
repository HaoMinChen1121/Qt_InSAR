#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QPointF>
#include <array>

namespace spatial {
struct RasterGrid {
    int width=0,height=0;
    std::array<double,6> affine{};
    QString registration;
    QPointF center(int col,int row) const {
        const auto& a=affine;
        return {a[0]+(col+.5)*a[1]+(row+.5)*a[2],a[3]+(col+.5)*a[4]+(row+.5)*a[5]};
    }
    QJsonObject json() const {
        QJsonArray a;
        for(double v:affine)a.append(v);
        return {{"width",width},{"height",height},{"affine",a},{"registration",registration}};
    }
};
}
