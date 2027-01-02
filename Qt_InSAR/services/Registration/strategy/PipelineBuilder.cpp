#include "services/Registration/strategy/PipelineBuilder.h"

#include "services/Registration/steps/DataReader.h"
#include "services/Registration/steps/TOPSARDeramp.h"
#include "services/Registration/steps/BurstMatcher.h"
#include "services/Registration/steps/OrbitInitializer.h"
#include "services/Registration/steps/CoarseCorrelator.h"
#include "services/Registration/steps/OffsetExtractor.h"
#include "services/Registration/steps/FineCorrelator.h"
#include "services/Registration/steps/PolynomialFitter.h"
#include "services/Registration/steps/EsdCorrector.h"
#include "services/Registration/steps/SincResampler.h"
#include "services/Registration/steps/QualityEvaluator.h"

QVector<IRegStep*> buildPipelineSteps(const RegistrationStrategy& strat)
{
    Q_UNUSED(strat)

    // 固定顺序约束: FineCorrelator 必须在 PolynomialFitter 之前
    // (多项式需要在精化后的点上拟合)
    QVector<IRegStep*> steps;
    steps << new DataReader
          << new TOPSARDeramp
          << new BurstMatcher
          << new OrbitInitializer
          << new CoarseCorrelator
          << new OffsetExtractor
          << new FineCorrelator
          << new PolynomialFitter
          << new EsdCorrector
          << new SincResampler
          << new QualityEvaluator;
    return steps;
}
