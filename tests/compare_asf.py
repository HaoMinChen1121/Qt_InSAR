"""Usage: python compare_asf.py ASF_corr.tif ASF_wrapped_phase.tif [--unw ASF_unw_phase.tif] [--ours geocoded]"""
import argparse
from pathlib import Path
from osgeo import gdal
import numpy as np

gdal.UseExceptions()
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("corr")
p.add_argument("wrapped")
p.add_argument("--unw")
p.add_argument("--ours", type=Path)
args = p.parse_args()
ref = gdal.Open(args.corr)
w, h = ref.RasterXSize, ref.RasterYSize
gt = ref.GetGeoTransform()
assert gt[1] > 0 and gt[5] < 0 and gt[2] == gt[4] == 0
bounds = (gt[0], gt[3]+h*gt[5], gt[0]+w*gt[1], gt[3])
print("Reference", ref.GetSpatialRef().GetAuthorityCode(None), w, h, gt)

def aligned(path):
    # Nearest neighbour preserves the phase branch and avoids mixing masked pixels.
    d = gdal.Warp("", str(path), format="MEM", dstSRS=ref.GetProjection(),
                  outputBounds=bounds, width=w, height=h, outputType=gdal.GDT_Float32,
                  resampleAlg="near", dstNodata=-9999)
    a = d.ReadAsArray()
    a[a == -9999] = np.nan
    return a

def phase_stats(name, a, b, mask):
    use = mask & np.isfinite(a) & np.isfinite(b)
    if not use.any():
        raise ValueError("No valid phase samples")
    delta = a[use].astype(float)-b[use]
    z = np.exp(1j*delta).mean()
    residual = np.angle(np.exp(1j*(delta-np.angle(z))))
    print(name, "n", delta.size, "circular bias rad", np.angle(z), "resultant", abs(z),
          "absolute residual P50/P95 rad", np.percentile(abs(residual), [50, 95]))

c, phase = aligned(args.corr), aligned(args.wrapped)
valid = np.isfinite(c)
print("ASF valid, mean, median", valid.sum(), np.nanmean(c,dtype=float), np.nanmedian(c))
if args.unw:
    phase_stats("ASF wrapped minus unwrapped",phase,aligned(args.unw),valid)
if args.ours:
    for metric in ("corr","coherence" if (args.ours/"S1_VV_coherence.tif").exists() else "phase_concentration"):
        x = aligned(args.ours / ("S1_VV_"+metric+".tif"))
        hit = np.isfinite(x)
        common = hit & valid
        if not common.any():
            raise ValueError("No overlapping pixels")
        print(metric, "IoU within ASF extent", common.sum()/(valid|hit).sum(),
              "mean, median, MAE vs ASF", x[common].mean(), np.median(x[common]), abs(x[common]-c[common]).mean())
    phase_stats("Our wrapped minus ASF, ASF corr >= 0.8",aligned(args.ours/"S1_VV_wrapped_phase.tif"),phase,c>=.8)
