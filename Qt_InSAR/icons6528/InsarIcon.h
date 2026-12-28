#pragma once
#include <QIcon>
#include <QSvgRenderer>
#include <QPainter>
#include <QPixmap>
#include <QDebug>
inline QIcon insarIcon(const QString &path) {
    QSvgRenderer svg(path);
    QIcon icon;
    if (!svg.isValid()) { qWarning() << "Invalid SVG" << path; return icon; }
    const int sizes[] = {16,20,24,28,30,32,36,40,48,60,64,80,96,128};
    for (int s : sizes) {
        QPixmap pix(s,s);
        pix.fill(Qt::transparent);
        QPainter painter(&pix);
        svg.render(&painter);
        painter.end();
        icon.addPixmap(pix);
    }
    return icon;
}
