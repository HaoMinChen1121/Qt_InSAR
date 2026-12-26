import sys,numpy as np
from osgeo import gdal
gdal.UseExceptions()
def read(key):
 d=gdal.Open(sys.argv[key])
 return d.GetGeoTransform(),d.ReadAsArray()
gt,a=read(1)
assert gt[1]==80 and gt[5]==-80 and gt[2]==gt[4]==0
g,c=read(2)
assert gt==g and a.shape==c.shape
print("threshold,pixels,east_mm_km,north_mm_km,R2,residual_rms_mm,roi_pixels,median_mm,std_mm,mad_mm")
for threshold in [.4,.6,.8]:
 y,x=np.where((a!=0)&np.isfinite(a)&(c>=threshold)&(c<=1))
 z=a[y,x].astype(float)*1000
 X=np.stack([np.ones(len(y)),(x-a.shape[1]/2)*gt[1]/1000,(y-a.shape[0]/2)*gt[5]/1000],axis=1)
 b=np.linalg.solve(X.T@X,X.T@z)
 r=z-X@b
 ref=a[1099:1129,849:879]*1000
 ref=ref[(ref!=0)&(c[1099:1129,849:879]>=threshold)]
 print(threshold,len(z),b[1],b[2],1-r.var()/z.var(),r.std(),len(ref),np.median(ref),ref.std(),np.median(abs(ref-np.median(ref))),sep=",")
