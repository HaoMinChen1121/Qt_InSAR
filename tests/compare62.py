from osgeo import gdal
import numpy as np
import sys
a,b=[gdal.Open(f) for f in sys.argv[1:]]
assert a.GetSpatialRef().IsSame(b.GetSpatialRef()) and np.allclose(a.GetGeoTransform(),b.GetGeoTransform(),rtol=0,atol=1e-7)
x,y=a.ReadAsArray(),b.ReadAsArray()
keep=(x!=a.GetRasterBand(1).GetNoDataValue())&(y!=b.GetRasterBand(1).GetNoDataValue())&np.isfinite(x+y)
d=x[keep].astype(float)-y[keep]
bias=np.median(d)
d-=bias
print("common, median offset rad, rmse rad, abs P95 rad, abs > pi",d.size,bias,np.sqrt(np.mean(d*d)),np.percentile(abs(d),95),np.sum(abs(d)>np.pi))
