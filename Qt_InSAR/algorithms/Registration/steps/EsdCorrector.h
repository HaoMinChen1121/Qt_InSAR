#ifndef REG_ESDCORRECTOR_H
#define REG_ESDCORRECTOR_H

#include "algorithms/Registration/steps/IRegStep.h"
#include <QJsonObject>
class GdalSlcReader;

// Step 8: TOPS ESD校正 — Burst重叠区干涉相位差→方位常数项修正
class EsdCorrector : public IRegStep {
public:
    static QJsonObject trace(PipelineContext&,GdalSlcReader&,GdalSlcReader&);
    bool execute(PipelineContext& ctx) override;
    QString name() const override { return QStringLiteral("8. ESD Corrector"); }
};

#endif
