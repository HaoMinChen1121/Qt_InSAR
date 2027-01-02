#include "renderers/RasterRenderer.h"
#include "renderers/ProductPresentation.h"
#include <qgspalettedrasterrenderer.h>

#include "renderers/Sentinel1RasterProvider.h"
#include "sensors/Sentinel1/SentinelZipProduct.h"
#include "io/GeoTIFF/TiffStreamDecoder.h"

#include <qgsrasterlayer.h>
#include <qgssinglebandgrayrenderer.h>
#include <qgssinglebandpseudocolorrenderer.h>
#include <qgsmultibandcolorrenderer.h>
#include <qgsrastershader.h>
#include <qgsrasterbandstats.h>
#include <qgscontrastenhancement.h>
#include <qgscolorrampshader.h>

#include <QColor>
#include <QPointer>
#include <QtGlobal>
#include <cmath>

// Keep the original gray and cyclic map stretches for products without
// display statistics. Never invent a range or enumerate component IDs by
// scanning the raster. A declared palette always uses the preview colors.
bool RasterRenderer::applyProductRenderer(QgsRasterLayer* layer,
                                           const bandStyle::Presentation& display)
{
    if (!layer || !layer->dataProvider() || !display.known()) return false;
    using Style = bandStyle::Style;
    const auto style = display.style;
    if (style == Style::Components || !display.legend.isEmpty()) {
        QgsPalettedRasterRenderer::ClassData palette;
        if (style == Style::Components) {
            for (auto id : display.band.nativeFields["classes"].toArray()) {
                const auto code = id.toDouble();
                if (code > 0 && std::floor(code) == code)
                    palette.append(QgsPalettedRasterRenderer::Class(code, bandStyle::classColor(code),
                                                                   QString::number(code, 'f', 0)));
            }
        } else {
            for (auto item : display.legend.split("  ", Qt::SkipEmptyParts)) {
                const int code = item.left(1).toInt();
                palette.append(QgsPalettedRasterRenderer::Class(code, bandStyle::color(code), item));
            }
        }
        if (palette.isEmpty()) return false;
        layer->setRenderer(new QgsPalettedRasterRenderer(layer->dataProvider(), 1, palette));
        return true;
    }
    if (style == Style::None) return false;
    if (display.preset().isEmpty() && display.product.sensor != "NISAR") {
        if (style == Style::Los) return false;
        if (style == Style::Coherence) applyCoherenceGray(layer);
        else if (style == Style::Wrapped) applyPhaseCyclic(layer);
        else applyAmplitudeGray(layer);
        return true;
    }
    const auto lo = display.range.first, hi = display.range.second;
    if (!(hi > lo)) return false;
    auto ramp = new QgsColorRampShader(lo, hi);
    ramp->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
    using Stop = QgsColorRampShader::ColorRampItem;
    QList<Stop> stops;
    const int intervals = style == Style::Los ? 2 : style == Style::Wrapped ? 6 : 4;
    for (int i = 0; i <= intervals; ++i) {
        const double value = lo + (hi - lo) * i / intervals;
        stops.append(Stop(value, QColor::fromRgb(bandStyle::pixel(style, value, lo, hi))));
    }
    ramp->setColorRampItemList(stops);
    auto shader = new QgsRasterShader(lo, hi);
    shader->setRasterShaderFunction(ramp);
    layer->setRenderer(new QgsSingleBandPseudoColorRenderer(layer->dataProvider(), 1, shader));
    return true;
}


// ----

void RasterRenderer::applyAutoRenderer(QgsRasterLayer* layer,
                                        const QString& layerName)
{
    if (!layer || !layer->dataProvider()) return;

    if (layerName.contains(QStringLiteral("_color")))
        applyColorRgb(layer);
    else if (layerName.contains("_corr") || layerName.contains("_phase_concentration"))
        applyCoherenceGray(layer);
    else if (layerName.contains(QStringLiteral("_unw_phase")))
        applyAmplitudeGray(layer);
    else if (layerName.contains(QStringLiteral("_phase")))
        applyPhaseCyclic(layer);
    else if (layerName.contains(QStringLiteral("_coh")))
        applyCoherenceGray(layer);
    else
        applyAmplitudeGray(layer);
}

// ----

void RasterRenderer::applyAmplitudeGray(QgsRasterLayer* layer)
{
    QgsRasterDataProvider* provider = layer->dataProvider();
    if (!provider) return;

    int band = 1;
    QgsSingleBandGrayRenderer* renderer =
        new QgsSingleBandGrayRenderer(provider, band);

    QgsContrastEnhancement* ce =
        new QgsContrastEnhancement(provider->dataType(band));
    ce->setContrastEnhancementAlgorithm(
        QgsContrastEnhancement::StretchToMinimumMaximum);
    renderer->setContrastEnhancement(ce);
    layer->setRenderer(renderer);

    // sentinel1zip: 统计计算在后台线程 (解码需 1~3s, 不能阻塞 UI)
    // 初始用 annotation 场景统计占位, 真实统计就绪后更新拉伸并重绘
    if (auto* sp = dynamic_cast<Sentinel1RasterProvider*>(provider)) {
        std::shared_ptr<TiffStreamDecoder> decoder = sp->bandDecoder();
        QPointer<QgsRasterLayer> layerPtr(layer);

        double pMin = 0, pMax = 0, pMean = 0, pStd = 0;
        if (decoder && decoder->sampledPresetStats(pMin, pMax, pMean, pStd)) {
            ce->setMinimumValue(pMin);
            ce->setMaximumValue(pMax);
        }

        insarbg::pool()->start(insarbg::makeRunnable([decoder, layerPtr]() {
            if (!decoder) return;
            decoder->ensureStats();   // 后台解码直至统计累积 (与预热共享缓存)
            double mn = 0, mx = 0, mean = 0, stdDev = 0;
            if (!decoder->sampledStats(mn, mx, mean, stdDev, 256, nullptr))
                return;
            double clipMin = qMax(mn, mean - 3.0 * stdDev);
            double clipMax = qMin(mx, mean + 3.0 * stdDev);
            QMetaObject::invokeMethod(layerPtr.data(),
                [layerPtr, clipMin, clipMax]() {
                    if (!layerPtr) return;
                    QgsSingleBandGrayRenderer* r =
                        dynamic_cast<QgsSingleBandGrayRenderer*>(layerPtr->renderer());
                    const QgsContrastEnhancement* old = r ? r->contrastEnhancement() : nullptr;
                    if (!r || !old) return;
                    QgsContrastEnhancement* newCe =
                        new QgsContrastEnhancement(*old);
                    newCe->setMinimumValue(clipMin);
                    newCe->setMaximumValue(clipMax);
                    r->setContrastEnhancement(newCe);   // 接管所有权
                    layerPtr->triggerRepaint();
                });
        }));
        return;
    }

    // 通用 GDAL 栅格: 原同步路径 (GDAL 统计快速)
    QgsRasterBandStats stats = provider->bandStatistics(
        band,
        Qgis::RasterBandStatistic::Min | Qgis::RasterBandStatistic::Max |
            Qgis::RasterBandStatistic::Mean | Qgis::RasterBandStatistic::StdDev,
        QgsRectangle(), 0);

    double clipMin = qMax(stats.minimumValue,
                          stats.mean - 3.0 * stats.stdDev);
    double clipMax = qMin(stats.maximumValue,
                          stats.mean + 3.0 * stats.stdDev);
    ce->setMinimumValue(clipMin);
    ce->setMaximumValue(clipMax);
}

// ----

void RasterRenderer::applyColorRgb(QgsRasterLayer* layer)
{
    // visualization/ *_color.tif: 3-band Byte RGB 直读
    QgsRasterDataProvider* provider = layer->dataProvider();
    if (!provider) return;
    QgsMultiBandColorRenderer* renderer =
        new QgsMultiBandColorRenderer(provider, 1, 2, 3);
    if (provider->bandCount() == 4) renderer->setAlphaBand(4);
    layer->setRenderer(renderer);
}

// ----

void RasterRenderer::applyPhaseCyclic(QgsRasterLayer* layer)
{
    QgsRasterDataProvider* provider = layer->dataProvider();
    if (!provider) return;

    int band = 1;
    QgsRasterBandStats stats = provider->bandStatistics(
        band, Qgis::RasterBandStatistic::Min | Qgis::RasterBandStatistic::Max,
        QgsRectangle(), 0);

    double pMin = stats.minimumValue;
    double pMax = stats.maximumValue;
    double pHalf     = (pMin + pMax) * 0.5;
    double pQuarter1 = pMin + (pMax - pMin) * 0.25;
    double pQuarter3 = pMin + (pMax - pMin) * 0.75;

    // Cyclic ramp blue → cyan → white → red → blue (end matches start)
    QgsColorRampShader* shaderFunc = new QgsColorRampShader(pMin, pMax);
    shaderFunc->setColorRampType(Qgis::ShaderInterpolationMethod::Linear);
    shaderFunc->setColorRampItemList({
        QgsColorRampShader::ColorRampItem(pMin,      QColor(0,   0,   255)),
        QgsColorRampShader::ColorRampItem(pQuarter1, QColor(0,   255, 255)),
        QgsColorRampShader::ColorRampItem(pHalf,     QColor(255, 255, 255)),
        QgsColorRampShader::ColorRampItem(pQuarter3, QColor(255, 0,   0)),
        QgsColorRampShader::ColorRampItem(pMax,      QColor(0,   0,   255)),
    });

    QgsRasterShader* shader = new QgsRasterShader();
    shader->setRasterShaderFunction(shaderFunc);

    QgsSingleBandPseudoColorRenderer* renderer =
        new QgsSingleBandPseudoColorRenderer(provider, band, shader);

    layer->setRenderer(renderer);
}

// ----

void RasterRenderer::applyCoherenceGray(QgsRasterLayer* layer)
{
    QgsRasterDataProvider* provider = layer->dataProvider();
    if (!provider) return;

    int band = 1;
    QgsSingleBandGrayRenderer* renderer =
        new QgsSingleBandGrayRenderer(provider, band);

    QgsContrastEnhancement* ce =
        new QgsContrastEnhancement(provider->dataType(band));
    ce->setContrastEnhancementAlgorithm(
        QgsContrastEnhancement::StretchToMinimumMaximum);
    ce->setMinimumValue(0.0);
    ce->setMaximumValue(1.0);
    renderer->setContrastEnhancement(ce);

    layer->setRenderer(renderer);
}
