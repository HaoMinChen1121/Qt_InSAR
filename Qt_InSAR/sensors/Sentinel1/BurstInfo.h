#ifndef BURSTINFO_H
#define BURSTINFO_H

#include <QString>
#include <QDateTime>

// ═══════════════════════════════════════════════════════════
//  单个 TOPS burst 的定位信息 (XML/qsar 元数据 → 测量 TIFF 行范围)
//  firstLine 语义: 全影像（measurement TIFF）中的起始行号,
//    以 annotation burstList 推导的 burstStartLines 为准;
//    byteOffset/(samples×4) 仅作一致性校验, 不作为定位规则
// ═══════════════════════════════════════════════════════════
struct BurstInfo {
    int       index = 0;         // 0-based burst 编号
    int       firstLine = 0;     // 全影像起始行号
    int       lines = 0;         // linesPerBurst (方位向行数)
    int       samples = 0;       // samplesPerBurst (距离向列数; qsar 源可为 0, 由栅格宽度补全)
    qint64    byteOffset = 0;    // TIFF 内字节偏移 (qsar 源无此字段, 为 0)
    QDateTime azimuthTime;       // burst 方位时间 (XML 定位依据)
    QDateTime sensingTime;       // burst 传感时间
    double    azimuthAnxTime = 0.0;  // 相对升交点方位时间 (秒)
    double    azimuthFmRate = 0.0;   // 方位调频率 (Hz/s; registered 产品无, 为 0)
    double    azimuthFrequency = 0.0; // 有效方位向 PRF (Hz)
    qint64    absoluteId = 0;         // 全局唯一 burst ID (跨影像匹配; qsar 源无, 为 0)
    // 多普勒质心多项式 (annotation dataDcPoly, SAFE 源按 burst 时间匹配填充):
    // f_DC(τ) = Σ dataDcPoly[k]·(τ − dcT0)^k, τ 为双程斜距时间 (s)
    QVector<double> dataDcPoly;
    double    dcT0 = 0.0;
    int       firstValidSample = 0;   // 预留 (annotation 目前流式跳过)
    int       lastValidSample = 0;
};

#endif // BURSTINFO_H
