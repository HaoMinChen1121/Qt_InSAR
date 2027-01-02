#include "algorithms/Registration/steps/BurstMatcher.h"
#include "algorithms/Registration/PipelineContext.h"
#include <QDebug>
#include <cmath>

bool BurstMatcher::execute(PipelineContext& ctx) {
    if (!ctx.isTopsar) return true;
    int N = ctx.data.burstCount;
    const auto& mT = ctx.data.masterBurstTimes;
    const auto& sT = ctx.data.slaveBurstTimes;

    const int sN = ctx.slaveBand->burstCount;
    if (N <= 0 || sN < N) {
        ctx.errorMessage = "Select a common burst extent in both SLCs";
        return false;
    }

    // ── 匹配链 ──
    // 1) 绝对 burst ID (annotation <burstId absolute=...>, 跨影像全局唯一)
    // 2) ANX 时间 (相对升交点方位时间, 消除跨天时间基线) + 整 burst 平移搜索
    // 3) 相对时间平移搜索 (无 ANX 数据时)
    // 4) 顺序降级
    const double kMaxDelta = 0.5;
    const auto& mIds = ctx.masterBand->burstAbsoluteIds;
    const auto& sIds = ctx.slaveBand->burstAbsoluteIds;
    const auto& mAnx = ctx.masterBand->burstAzimuthAnxTimes;
    const auto& sAnx = ctx.slaveBand->burstAzimuthAnxTimes;


    ctx.burstPairs.resize(N);
    int matched = 0;
    QString method;

    // Absolute IDs can change across repeat passes. Require a complete,
    // contiguous ID match before preferring it over ANX time.
    if (mIds.size() >= N && sIds.size() >= sN) {
        for (int d = 0; d <= sN - N; ++d) {
            bool same = true;
            for (int i = 0; i < N; ++i)
                if (mIds[i] <= 0 || sIds[i+d] != mIds[i]) same = false;
            if (!same) continue;
            ctx.burstMatchMethod="absolute_id";
            for (int i = 0; i < N; ++i) ctx.burstPairs[i] = {i, i+d, 0.0, true};
            return true;
        }
    }
    if (mAnx.size() >= N && sAnx.size() >= sN
        && (N == 1 || (mAnx[1] > mAnx[0] && sAnx[1] > sAnx[0]))) {
        method = QStringLiteral("ANX time + shift search");
        int bestShift = 0;
        double bestCost = 1e18, bestMean = 0;
        for (int d = 0; d <= sN - N; ++d) {
            double sum = 0, cost = 0;
            for (int i = 0; i < N; ++i) {
                const double diff = mAnx[i] - sAnx[i+d];
                sum += diff;
                cost += diff * diff;
            }
            if (cost < bestCost) { bestCost = cost; bestMean = sum/N; bestShift = d; }
        }
        for (int i = 0; i < N; ++i) {
            int j = i + bestShift;
            if (j < 0 || j >= sN) { ctx.burstPairs[i] = {i, j, 1e9, false}; continue; }
            double delta = std::abs(mAnx[i] - sAnx[j] - bestMean);
            ctx.burstPairs[i] = {i, j, delta, delta < kMaxDelta};
            if (delta < kMaxDelta) ++matched;
        }
    } else if (sN == N && mT.size() >= N && sT.size() >= sN) {
        method = QStringLiteral("relative time + shift search");
        QVector<double> mRel(N), sRel(sN);
        for (int i = 0; i < N; ++i) mRel[i] = mT[0].msecsTo(mT[i]) / 1000.0;
        for (int j = 0; j < sN; ++j) sRel[j] = sT[0].msecsTo(sT[j]) / 1000.0;
        int bestShift = 0; double bestCost = 1e18;
        for (int d = 0; d <= sN - N; ++d) {
            double sum = 0, sumSq = 0;
            for (int i = 0; i < N; ++i) {
                double diff = mRel[i] - sRel[i + d];
                sum += diff; sumSq += diff * diff;
            }
            double var = sumSq / N - (sum / N) * (sum / N);
            double cost = var + std::abs(sum / N) * 1e-6;  // 优先接近零均值
            if (cost < bestCost) { bestCost = cost; bestShift = d; }
        }
        for (int i = 0; i < N; ++i) {
            int j = i + bestShift;
            double delta = std::abs(mRel[i] - sRel[j]);
            ctx.burstPairs[i] = {i, j, delta, delta < kMaxDelta};
            if (delta < kMaxDelta) ++matched;
        }
    } else {
        if (sN == N) {
            ctx.burstMatchMethod="sequential_fallback";
            qWarning() << "No timing metadata, assuming sequential burst order";
            for (int i = 0; i < N; ++i) ctx.burstPairs[i] = {i, i, 0.0, true};
            return true;
        }
        method = QStringLiteral("missing burst timing");
    }

    ctx.burstMatchMethod=method;
    qDebug() << QStringLiteral("[Step2] matched %1/%2 bursts by %3").arg(matched).arg(N).arg(method);
    if (matched < N) {
        ctx.errorMessage = QStringLiteral("Only %1/%2 bursts matched. Select the common burst extent.").arg(matched).arg(N);
        return false;
    }
    return true;
}
