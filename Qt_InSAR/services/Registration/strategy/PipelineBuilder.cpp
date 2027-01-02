#include "services/Registration/strategy/PipelineBuilder.h"

#include "algorithms/Registration/steps/DataReader.h"
#include "algorithms/Registration/steps/TOPSARDeramp.h"
#include "algorithms/Registration/steps/BurstMatcher.h"
#include "algorithms/Registration/steps/OrbitInitializer.h"
#include "algorithms/Registration/steps/CoarseCorrelator.h"
#include "algorithms/Registration/steps/OffsetExtractor.h"
#include "algorithms/Registration/steps/FineCorrelator.h"
#include "algorithms/Registration/steps/PolynomialFitter.h"
#include "algorithms/Registration/steps/EsdCorrector.h"
#include "algorithms/Registration/steps/SincResampler.h"
#include "algorithms/Registration/steps/QualityEvaluator.h"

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
