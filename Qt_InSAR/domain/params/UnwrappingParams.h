#pragma once
#include <QString>
struct UnwrappingParams {
    QString radarLookup;
    bool mapGrid=true;
    double coherenceThreshold=.60, concentrationThreshold=.80;
    int minRegionSize=100;
    QString phasePath, coherencePath, concentrationPath, maskPath, outputDir, polarization;
};
