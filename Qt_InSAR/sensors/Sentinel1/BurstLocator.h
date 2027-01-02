#ifndef BURSTLOCATOR_H
#define BURSTLOCATOR_H

#include "sensors/Sentinel1/BurstInfo.h"
#include <QVector>
#include <QString>

struct SarBandDescriptor;
struct QsarBand;

// ═══════════════════════════════════════════════════════════
//  Burst 定位: 把两种元数据来源归一化为 BurstInfo 列表
//   来源1: 原始 SAFE (Sentinel1Product 解析的 SarBandDescriptor)
//   来源2: registered .qsar 产品 (配准阶段落盘的 QsarBand)
//  定位规则: firstLine 以 burstStartLines 为主导 (已由产品解析验证),
//   byteOffset/(samples×4) 只做一致性校验并告警, 不强制换算
// ═══════════════════════════════════════════════════════════
class BurstLocator {
public:
    static QVector<BurstInfo> fromBand(const SarBandDescriptor& b);
    static QVector<BurstInfo> fromQsarBand(const QsarBand& b);

    // 一致性校验: 行号连续/尺寸合法/时间单调/不超总行数
    // 返回空串 = 通过; 非空 = 错误描述
    static QString validate(const QVector<BurstInfo>& list, int totalLines);
};

#endif // BURSTLOCATOR_H
