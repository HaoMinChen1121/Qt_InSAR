#pragma once
#include <QAction>
#include <QHash>
#include "resources/icons6528/InsarIcon.h"

namespace IconManager {
// GUI thread only. Qt derives disabled and selected variants from Normal.
inline QIcon icon(const QString &key, const QIcon &fallback = QIcon())
{
    if (key.isEmpty() || qEnvironmentVariableIntValue("INSAR_LEGACY_ICONS") == 1)
        return fallback;
    static QHash<QString, QIcon> cache;
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return it.value();
    const auto result = insarIcon(QStringLiteral(":/insar/") + key + QStringLiteral(".svg"));
    if (result.isNull())
        return fallback;
    cache.insert(key, result);
    return result;
}

inline void apply(QAction *action, const QString &id)
{
    static const QHash<QString, QString> bindings = {
        {"actOpen", "project/folder-open"},
        {"actLoadWF", "project/folder-open"},
        {"actOpenQsar", "project/folder-open"},
        {"actSave", "project/device-floppy"},
        {"actSaveWF", "project/device-floppy"},
        {"actNewWF", "project/file-plus"},
        {"actImportList", "project/file-import"},
        {"actAddRaster", "project/file-import"},
        {"actPickIfg", "project/file-import"},
        {"exportQA647", "project/file-export"},
        {"actReport", "project/file-export"},
        {"actUndo", "project/arrow-back-up"},
        {"actRedo", "project/arrow-forward-up"},
        {"actOrbitSettings", "project/settings"},
        {"actHelp", "project/help"},
        {"actOpenS1", "sar/satellite"},
        {"actOpenNisar", "sar/satellite"},
        {"actOpenAlos", "sar/satellite"},
        {"actOpenTsx", "sar/satellite"},
        {"actOpenGf3", "sar/satellite"},
        {"actMeta", "sar/file-code"},
        {"actBurstExtract", "sar/scissors"},
        {"actAddPair", "sar/layers-intersect"},
        {"actLosProbe2", "map/ruler-measure"},
        {"actExecGeo", "map/globe-poi"},
        {"actExecReg", "process/focus-2"},
        {"actAdvReg", "process/adjustments"},
        {"actAdvIfg", "process/adjustments"},
        {"actAdvFW", "process/adjustments"},
        {"actExecIfg", "process/ripple"},
        {"actExecFW", "process/timeline"},
        {"actRunWF", "process/sitemap"},
        {"actStartBatch", "process/sitemap"},
        {"actTerrainUse", "process/focus-2"},
        {"actTerrainDirectory", "project/folder-open"},
        {"actManageTerrain", "map/stack-2"},
        {"actOpenTerrainProduct", "project/folder-open"},
        {"actSaveTerrainProduct", "project/device-floppy"},
        {"actTerrainOpen", "terrain/mountain"},
        {"actDemDiff", "terrain/mountain"},
        {"actTerrainCrs", "terrain/world"},
        {"actExecDef", "los/arrows-diagonal"},
        {"actOpenLosResult", "project/folder-open"},
        {"actVerticalPoint", "los/map-pin"},
        {"actVerticalAudit", "los/chart-bar"},
        {"actImportLosTiff", "project/file-import"},
        {"actLosProbe0", "los/map-pin"},
        {"actLosProbe1", "los/note"},
        {"actLosProbe3", "los/polygon"},
        {"actLosProfile", "los/chart-line"},
        {"actLosRegions", "los/chart-bar"},
        {"actAsfDiagnostics", "asf/arrows-diff"},
    };
    const auto replacement = icon(bindings.value(id));
    if (!replacement.isNull())
        action->setIcon(replacement);
}
} // namespace IconManager
