#pragma once
#include "sensors/NISAR/NisarRun.h"

namespace pipeline7 {
// Keep the native reader's parameter encoding in one place. Reference may
// also be an interactive selector (auto, all, cc) in the professional dialog.
struct NisarJob {
    int mode;
    QString input, secondary, output;
    QString frequency, polarization;
    double threshold;
    int sign;
    QString reference, window, dem;

    QString bandParameters() const {
        return frequency + " " + polarization + " " + QString::number(threshold, 'g', 16);
    }
};
inline QJsonObject runNisar(const NisarJob &job) {
    return nisar68::execute(job.mode, job.input, job.secondary, job.output,
                            job.bandParameters(), job.sign, job.reference,
                            job.window, job.dem);
}
} // namespace pipeline7
