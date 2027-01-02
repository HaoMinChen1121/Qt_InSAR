#pragma once
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QMutex>
#include <QTextStream>
namespace { inline void corePathLog(const QString& msg) {
    qDebug() << msg;
    static QMutex m; QMutexLocker lock(&m);
    QString path = QCoreApplication::applicationDirPath() + "/profile_sinc.txt";
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::WriteOnly)) {
        QTextStream ts(&f); ts << msg << "\n";
    }
}}
