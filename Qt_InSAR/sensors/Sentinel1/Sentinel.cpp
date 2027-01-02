#include "services/Unified/ServiceCall.h"
#include "services/Deformation/LosService.h"
#include "products/ProductReader.h"
#include "services/Geocoding/GeocodingServiceImpl.h"
#include "services/Interferometry/InterferogramServiceImpl.h"
#include "services/Registration/RegistrationServiceImpl.h"

namespace pipeline7 {
namespace {
// Batch jobs may reuse a confirmed local profile. A project file cannot
// acknowledge a new datum or geoid on behalf of the operator. The original
// services still validate the DEM and grid against the raster metadata.
void loadTerrain(const QString &file, TerrainProfile &profile) {
  if (file.isEmpty())
    return;
  check(QFileInfo(file).isFile() && !terrain::isTerrainQuality(file) &&
            TerrainProfile::load(file, profile) && profile.ready(),
        "请在 DEM / DSM 中确认并保存高程单位、垂直基准与改正格网 " + file);
  if (profile.needsGrid())
    check(QFileInfo(profile.grid).isFile(), "缺少高程改正格网 " + profile.grid);
}
platform7::SarProduct s1Product(const QString &file, const QString &type,
                                const QString &pol) {
  auto p = platform7::readProduct(file);
  check(p.error.isEmpty(), p.error + " " + file);
  check((p.sensor.isEmpty() || p.sensor == "S1") && p.type == type,
        "请提供 Sentinel-1 " + type + " 产品");
  for (const auto &band : p.bands)
    if (band.polarization == pol)
      return p;
  throw std::runtime_error(("产品缺少极化 " + pol).toUtf8().constData());
}
} // namespace

QString sentinel(const Request &j, Control &ctl, Progress tick) {
  check(!ctl.stop, "操作已取消");
  auto dem = j.options["dem"].toString();
  if (j.key == "S1/register") {
    RegistrationParams params;
    params.useAutomaticIwRegistration();
    params.productMode = ProductMode::TOPS_IW;
    params.masterProductPath = j.input;
    params.slaveProductPath = j.secondary;
    params.masterDisplayName = QFileInfo(j.input).completeBaseName();
    params.slaveDisplayName = QFileInfo(j.secondary).completeBaseName();
    params.outputDir = j.output;
    params.demPath =
        dem.isEmpty() ? qEnvironmentVariable("INSAR_TERRAIN_DEM") : dem;
    loadTerrain(params.demPath, params.terrainProfile);
    return callService<RegistrationServiceImpl>(params, ctl, tick);
  }
  if (j.key == "S1/ifg" || j.key == "S1/diff_ifg") {
    auto reg = s1Product(j.secondary, "RegisteredSLC", j.pol);
    InterferogramParams params;
    params.masterQsarPath = j.input;
    params.slaveQsarPath = j.secondary;
    params.masterProductDisplay = QFileInfo(j.input).completeBaseName();
    params.slaveProductDisplay = reg.nativeFields["sourceSlave"].toString(
        QFileInfo(j.secondary).completeBaseName());
    params.outputDir = j.output;
    params.rangeLooks = j.options["range"].toInt(params.rangeLooks);
    params.azimuthLooks = j.options["azimuth"].toInt(params.azimuthLooks);
    params.enableDifferential = j.key == "S1/diff_ifg";
    params.demPath = dem;
    loadTerrain(dem, params.terrainProfile);
    return callService<InterferogramServiceImpl>(params, ctl, tick);
  }
  if (j.key == "S1/geocode") {
    auto p = s1Product(j.input, "UnwrappedPhase", j.pol);
    check(p.domain == "radar", "地理编码需要雷达坐标解缠产品");
    GeocodingParams params;
    for (const auto &b : p.bands) {
      if (b.role != "unwrapped" || b.polarization != j.pol ||
          QFileInfo(b.file).fileName() != "S1_" + j.pol + "_unw_phase.tif")
        continue;
      params.radarPhase = b.file;
      break;
    }
    check(!params.radarPhase.isEmpty(), "未找到 Sentinel-1 雷达解缠主相位");
    if (j.options["interpolate"].toBool())
      params.phaseSampling = GeocodingParams::PhaseSampling::ComponentBilinear;
    return callService<GeocodingServiceImpl>(params, ctl, tick);
  }
  if (j.key == "S1/los") {
    auto p = s1Product(j.input, "GeocodedPhase", j.pol);
    check(p.domain == "map" && QFileInfo(los::band(j.input, "unw_phase"))
                                       .fileName()
                                       .section('_', 1, 1) == j.pol,
          "LOS 需要对应极化的地图相位");
    los::Options params;
    params.input = j.input;
    params.output = j.output;
    params.roi = j.roi();
    params.grade = j.options["grade"].toInt(params.grade);
    params.obs = los::observation(j.input);
    // Never synthesize a physical convention for a legacy product.
    los::factor(params.obs);
    return los::run(params, [&](int n) {
      tick(n, "Sentinel-1 · LOS 位移");
      return !ctl.stop;
    });
  }
  throw std::runtime_error("未知 Sentinel-1 处理操作");
}
} // namespace pipeline7
