#pragma once
#include <QString>
#include <QRect>
#include <QJsonObject>
#include <vector>
#include <atomic>
#include <functional>
namespace experiment {
struct Tile{int w,h;std::vector<float> phase,coh,valid,water;};
struct Options {
    QString phase, coherence, validity, water, asf, output, exe;
    double threshold=.3;
    bool mcf=false;
    double looks=23.8;
    bool sweep=false;
    bool tileOnly=false,absoluteComponents=false;
    int parallelLimit=16;
    QString mapValidity,productPol, source,filterHistory;
    bool nativeRadar=false,diagnostics=false;
    int minimumPixels=100;
    int maxComponents=256;
    int componentCost=300;
    std::vector<int> rowCuts,splitParents,splitChildren;
    bool refineDomain=false;
    QRect ownedCore;
    QJsonObject *componentStats=nullptr;
    std::function<void(int)> progress;
    QString radarPhase,radarCoh,lookup;
    Tile *data=nullptr;
    std::function<void(qint64,qint64)> processMemory;
};
QString produce(const Options&,const std::atomic_bool&);
QString run(const Options&, const std::atomic_bool&);
}
