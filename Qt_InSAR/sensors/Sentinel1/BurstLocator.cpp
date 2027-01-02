#include "sensors/Sentinel1/BurstLocator.h"
#include "io/ISarProduct.h"
#include "domain/QsarProduct.h"

#include <QDebug>

namespace {

// burstStartLines 缺失时按连续布局回退 (b·linesPerBurst)
int resolveFirstLine(int index, int linesPerBurst,
                     const QVector<int>& startLines)
{
    if (index >= 0 && index < startLines.size())
        return startLines[index];
    return index * linesPerBurst;
}

template<typename T>
bool validAt(const QVector<T>& v, int i) { return i >= 0 && i < v.size(); }

} // namespace

QVector<BurstInfo> BurstLocator::fromBand(const SarBandDescriptor& b)
{
    QVector<BurstInfo> out;
    const int N = b.burstCount;
    if (N <= 0 || b.linesPerBurst <= 0) {
        qWarning() << "[BurstLocator] band has no valid burst layout"
                   << "(burstCount=" << N << "linesPerBurst=" << b.linesPerBurst << ")";
        return out;
    }
    out.reserve(N);
    for (int i = 0; i < N; ++i) {
        BurstInfo bi;
        bi.index = i;
        bi.firstLine = resolveFirstLine(i, b.linesPerBurst, b.burstStartLines);
        bi.lines = b.linesPerBurst;
        bi.samples = b.samplesPerBurst;
        bi.byteOffset = validAt(b.burstByteOffsets, i) ? b.burstByteOffsets[i] : 0;
        if (validAt(b.burstAzimuthTimes, i)) bi.azimuthTime = b.burstAzimuthTimes[i];
        if (validAt(b.burstSensingTimes, i)) bi.sensingTime = b.burstSensingTimes[i];
        if (validAt(b.burstAzimuthAnxTimes, i)) bi.azimuthAnxTime = b.burstAzimuthAnxTimes[i];
        bi.azimuthFmRate = b.azimuthFmRate;
        bi.azimuthFrequency = b.azimuthFrequency;
        if (validAt(b.burstAbsoluteIds, i)) bi.absoluteId = b.burstAbsoluteIds[i];

        // byteOffset 一致性校验 (仅告警): burstStartLines 是定位主导,
        // 该公式只在 "byteOffset=像素数据偏移 且 每像素 I16+I16=4B" 时成立
        if (bi.byteOffset > 0 && bi.samples > 0) {
            const qint64 expected = bi.byteOffset
                / (static_cast<qint64>(bi.samples) * 4);
            if (expected != bi.firstLine) {
                qWarning().nospace() << "[BurstLocator] burst " << (i + 1)
                    << " byteOffset check mismatch: byteOffset/(samples*4)="
                    << expected << " vs burstStartLines=" << bi.firstLine
                    << " (using burstStartLines)";
            }
        }
        out.append(bi);
    }
    return out;
}

QVector<BurstInfo> BurstLocator::fromQsarBand(const QsarBand& b)
{
    QVector<BurstInfo> out;
    const int N = b.burstCount;
    if (N <= 0 || b.linesPerBurst <= 0) {
        qWarning() << "[BurstLocator] qsar band has no valid burst layout"
                   << "(burstCount=" << N << "linesPerBurst=" << b.linesPerBurst << ")";
        return out;
    }
    out.reserve(N);
    for (int i = 0; i < N; ++i) {
        BurstInfo bi;
        bi.index = i;
        bi.firstLine = resolveFirstLine(i, b.linesPerBurst, b.burstStartLines);
        bi.lines = b.linesPerBurst;
        bi.samples = 0;   // qsar 无 samplesPerBurst, 由 BurstView 以栅格宽度补全
        bi.byteOffset = 0;
        if (validAt(b.burstAzimuthTimes, i)) bi.azimuthTime = b.burstAzimuthTimes[i];
        bi.azimuthFmRate = 0.0;   // registered 产品已 deramp, sidecar 记录 n/a
        bi.azimuthFrequency = b.azimuthFrequency;
        out.append(bi);
    }
    return out;
}

QString BurstLocator::validate(const QVector<BurstInfo>& list, int totalLines)
{
    if (list.isEmpty())
        return QStringLiteral("burst 列表为空");
    const int N = list.size();
    for (int i = 0; i < N; ++i) {
        const BurstInfo& bi = list[i];
        if (bi.lines <= 0)
            return QStringLiteral("burst %1: lines=%2 非法").arg(i + 1).arg(bi.lines);
        if (bi.firstLine < 0)
            return QStringLiteral("burst %1: firstLine=%2 非法").arg(i + 1).arg(bi.firstLine);
        if (totalLines > 0 && bi.firstLine + bi.lines > totalLines)
            return QStringLiteral("burst %1: 行范围 [%2,%3) 超出影像总行数 %4")
                .arg(i + 1).arg(bi.firstLine).arg(bi.firstLine + bi.lines).arg(totalLines);
        if (i > 0) {
            const BurstInfo& prev = list[i - 1];
            if (bi.firstLine <= prev.firstLine)
                return QStringLiteral("burst %1: firstLine=%2 不递增 (前一 burst=%3)")
                    .arg(i + 1).arg(bi.firstLine).arg(prev.firstLine);
            if (bi.firstLine != prev.firstLine + prev.lines)
                qWarning().nospace() << "[BurstLocator] burst " << (i + 1)
                    << " firstLine=" << bi.firstLine << " 非紧邻上一 burst 末尾 ("
                    << (prev.firstLine + prev.lines) << ") — 中间可能有间隙/黑行";
            if (bi.azimuthTime.isValid() && prev.azimuthTime.isValid()
                && bi.azimuthTime <= prev.azimuthTime)
                return QStringLiteral("burst %1: azimuthTime 非单调递增").arg(i + 1);
        }
    }
    return QString();
}
