#pragma once
#include <QString>
#include <atomic>
namespace experiment {
struct Options {
    QString phase, coherence, validity, water, asf, output, exe;
    double threshold=.6;
    bool mcf=false;
};
QString run(const Options&, const std::atomic_bool&);
}
