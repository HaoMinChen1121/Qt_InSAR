#pragma once
#include <QString>
#include <atomic>
namespace experiment {
struct Options {
    QString phase, coherence, validity, water, asf, output, exe;
    double threshold=.3;
    bool mcf=false;
    double looks=23.8;
    bool sweep=false;
    QString radarPhase,radarCoh,lookup;
};
QString run(const Options&, const std::atomic_bool&);
}
