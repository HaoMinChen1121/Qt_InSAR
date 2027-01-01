#pragma once
#include <QRect>
#include <QString>
struct UnwrappingParams {
    QString radarLookup;
    QRect nisarWindow;
    bool mapGrid=true;
    bool snaphu=true,mcf=false,diagnostics=false;
    int mode=0; // map, radar reuse, radar refilter, filter only
    double looks=23.8;
    QString source,validity,filterHistory;
    double coherenceThreshold=.30, concentrationThreshold=.80;
    int minRegionSize=100;
    QString phasePath, coherencePath, concentrationPath, maskPath, outputDir, polarization;
};
