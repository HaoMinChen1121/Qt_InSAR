"""Diagnostic for this 20211118/30 pair only. No phase surface is fitted.
Use V6.0 outputs, the ASF corr and wrapped phase, and two IW1 XML and EOF pairs.
Requires scipy, numpy and GDAL. Pass paths in chronological order.
"""
from datetime import datetime
import argparse
from pathlib import Path
from xml.etree import ElementTree as ET
import numpy as np
from osgeo import gdal, osr
from scipy.interpolate import CubicHermiteSpline

gdal.UseExceptions()
osr.UseExceptions()
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("v60",type=Path)
parser.add_argument("asf_corr")
parser.add_argument("asf_wrapped")
parser.add_argument("xml",nargs=2)
parser.add_argument("eof",nargs=2)
args=parser.parse_args()

def orbit(path, precise):
    root=ET.parse(path)
    vectors=[]
    times=[]
    fields="X Y Z VX VY VZ".split() if precise else [a+"/"+b for a in ("position","velocity") for b in "xyz"]
    for row in root.findall(".//OSV" if precise else ".//orbit"):
        utc=datetime.fromisoformat(row.findtext("UTC" if precise else "time").split("=")[-1])
        seconds=(utc-utc.replace(hour=12,minute=50,second=38,microsecond=0)).total_seconds()
        if abs(seconds)<110:
            vectors.append([float(row.findtext(key)) for key in fields])
            times.append(seconds)
    v=np.array(vectors)
    return CubicHermiteSpline(times,v[:,:3],v[:,3:],extrapolate=False)

def load(path):
    ds=gdal.Open(str(path))
    assert ds.GetGeoTransform()==(490600,80,0,4571000,0,-80) and ds.GetSpatialRef().GetAuthorityCode(None)=="32643"
    band=ds.GetRasterBand(1)
    data=band.ReadAsArray()[::10,::10].copy()
    data[data==band.GetNoDataValue()]=np.nan
    return data

def ranges(o,points):
    times=np.zeros(len(points))
    for _ in range(8):
        v=o(times,1)
        times+=((points-o(times))*v).sum(1)/(v*v).sum(1)
    return np.linalg.norm(points-o(times),axis=1)

c=load(args.v60/"S1_VV_corr.tif")
a=load(args.asf_corr)
delta=load(args.v60/"S1_VV_wrapped_phase.tif")-load(args.asf_wrapped)
y,x=np.where((c>=.6)&(a>=.8)&np.isfinite(delta))
s=osr.SpatialReference()
s.ImportFromEPSG(32643)
t=osr.SpatialReference()
t.ImportFromEPSG(4978)
xyz=np.c_[490640+x*800,4570960-y*800,np.full(len(x),2400.)]
points=np.array(osr.CoordinateTransformation(s,t).TransformPoints(xyz))
dr=[ranges(orbit(g,True),points)-ranges(orbit(f,False),points) for f,g in zip(args.xml,args.eof)]
phase=(dr[1]-dr[0])*4*np.pi*5400000454/299792458
assert np.isfinite(phase).all()
print("samples",len(x))
for sign in (0,1,-1):
    z=np.exp(1j*(delta[y,x]-sign*phase))
    print("sign, resultant, circular bias, absolute centered P50/P95 rad",sign,abs(z.mean()),
          np.angle(z.mean()),np.percentile(abs(np.angle(z/z.mean())),[50,95]))
