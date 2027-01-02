#pragma once
#include <QString>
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
    bool tileOnly=false;
    int parallelLimit=4;
    QString mapValidity,productPol, source,filterHistory;
    bool nativeRadar=false,diagnostics=false;
    int minimumPixels=100;
    std::function<void(int)> progress;
    QString radarPhase,radarCoh,lookup;
    Tile *data=nullptr;
};
QString produce(const Options&,const std::atomic_bool&);
QString run(const Options&, const std::atomic_bool&);
}
