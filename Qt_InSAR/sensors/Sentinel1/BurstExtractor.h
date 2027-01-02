#ifndef BURSTEXTRACTOR_H
#define BURSTEXTRACTOR_H

#include "sensors/Sentinel1/BurstInfo.h"
#include "domain/SarSensorInfo.h"

#include <QString>
#include <functional>
#include <QVector>
#include <QList>

class BurstView;

// ═══════════════════════════════════════════════════════════
//  Burst 提取器: 逻辑视图 → 独立复数 TIFF + 元数据 sidecar
//  非破坏性: 源文件永远只读; 只写用户指定的输出目录
//  输出格式: GDT_CFloat32 单波段复数 (complex64) — 测试工件,
//    不是 Sentinel-1 原始产品复刻 (sidecar 明确记录格式转换链)
//  sidecar 同时落盘配准上下文 (orbit/sensor), 供 BurstExtractProduct
//  把提取工件还原成可配准的单 burst 产品
// ═══════════════════════════════════════════════════════════
class BurstExtractor {
public:
    struct Options {
        std::function<bool()> cancelled;
        bool overwrite = false;       // 目标已存在时覆盖
        bool writeSidecar = true;     // 写 {baseName}.json 元数据

        // ── 配准上下文 (可空; SAFE 源应全量填充) ──
        const SarSensorInfo* sensorInfo = nullptr;       // 传感器元数据
        const QList<OrbitStateVector>* orbitVectors = nullptr; // 轨道状态矢量
        QString orbitDirection;        // "Ascending" / "Descending"
        QString source;                // "SAFE" / "registered_qsar" (sidecar 记录)
        qint64 burstAbsoluteId = 0;    // SAFE 源 band.burstAbsoluteIds[i]
        double azimuthSteeringRate = 0.0;
    };

    // 单个 burst: {outDir}/{baseName}.tif (+ .json)
    static bool extract(BurstView& view, const QString& outDir,
                        const QString& baseName, const Options& opt);

    // 批量: 同一栅格源的多个 burst, 命名 {role}_{date}_{swath}_{pol}_B{NN}.tif
    // 返回成功个数
    static int extractAll(const QString& rasterPath,
                          const QVector<BurstInfo>& bursts,
                          const QString& outDir,
                          const QString& rolePrefix,
                          const QString& swath, const QString& pol,
                          const QString& date,
                          const Options& opt);

    // 命名: date 非空 → {role}_{date}_{swath}_{pol}_B{NN}; 空 → 无日期段
    static QString makeBaseName(const QString& role, const QString& swath,
                                const QString& pol, int burstIndex,
                                const QString& date = QString());
};

#endif // BURSTEXTRACTOR_H
