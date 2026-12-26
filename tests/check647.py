"""Run with a compiled stages647 test executable as argument."""
import sys,tempfile,json,subprocess,zipfile
from pathlib import Path
from osgeo import gdal,osr
import numpy as np
gdal.UseExceptions()
with tempfile.TemporaryDirectory() as td:
    root=Path(td)
    (root/'radar').mkdir()
    def write(name,data,t,geo=False):
        a=np.atleast_3d(data)
        h,w,n=a.shape
        ds=gdal.GetDriverByName("GTiff").Create(str(root/name),w,h,n,t)
        if geo:
            ds.SetGeoTransform([490600,80,0,4571000,0,-80])
            s=osr.SpatialReference();s.ImportFromEPSG(32643);ds.SetSpatialRef(s)
            ds.SetMetadataItem("RADAR_SHAPE","128x128")
        for i in range(n):ds.GetRasterBand(i+1).WriteArray(a[:,:,i])
    y,x=np.indices((128,128))
    write('radar/S1_VV_ifg.tif',np.exp(1j*x/20),gdal.GDT_CFloat32)
    write('radar/S1_VV_coh.tif',np.full(x.shape,.8),gdal.GDT_Float32)
    write('radar/S1_VV_validity.tif',np.ones_like(x),gdal.GDT_Byte)
    subprocess.check_call([sys.argv[1],td,'filter'])
    phase=root/'S1_VV_unw_phase.tif'
    lut=root/'S1_VV_radar_index.tif'
    write(lut.name,y*128+x+1,gdal.GDT_Int32,True)
    write('S1_VV_radar_offset.tif',np.full((128,128,2),8192),gdal.GDT_Int16,True)
    write(phase.name,x+y+1000*(x>=64),gdal.GDT_Float32)
    write('S1_VV_conncomp.tif',1+(x>=64),gdal.GDT_UInt32)
    for k in ['mask','reliability','reason']:write('S1_VV_'+k+'.tif',np.ones_like(x),gdal.GDT_Byte)
    (root/'unwrap_quality.json').write_text(json.dumps(dict(mapGrid=False,output=phase.name,radarLookup=str(lut))))
    subprocess.check_call([sys.argv[1],str(phase),'geo'])
    geo=next(root.glob('S1_GEO*'))
    arr=gdal.Open(str(geo/'S1_VV_unw_phase_geo.tif')).ReadAsArray()
    assert arr[5,10]==15.5 and arr[5,63]==68 and arr[5,64]==1069.5
    assert np.array_equal(gdal.Open(str(geo/'S1_VV_conncomp_geo.tif')).ReadAsArray(),1+(x>=64))
    zs=list(root.rglob('*.zip'));assert len(zs)==2
    for z in zs:
        with zipfile.ZipFile(z) as f:assert not f.testzip() and len(f.namelist())==2
    print('PASS')
