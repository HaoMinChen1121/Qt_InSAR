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
    qa=json.loads((geo/'geocoded_quality.json').read_text())['comparison']
    assert qa['reasonCounts']['differentComponent']==127 and qa['reasonCounts']['edge']==255
    delta=gdal.Open(str(geo/'S1_VV_interp_delta_geo.tif')).ReadAsArray()
    reasons=gdal.Open(str(geo/'S1_VV_interp_reason_geo.tif')).ReadAsArray()
    assert np.all(reasons[:127,63]==6) and np.all(reasons[-1]==3)
    assert np.all(delta[reasons==1]==.5) and np.all(delta[reasons!=1]==0)
    assert abs(qa['rmseRad']-np.sqrt(np.mean(delta.astype(float)**2)))<1e-9
    fq=json.loads(next(root.glob('S1_FLT*/filtered_quality.json')).read_text())
    assert fq['filterQuality']['commonCells']>0 and fq['processingHistory']
    (root/'unwrap_quality.json').write_text(json.dumps(dict(mapGrid=False,output=phase.name,radarLookup='missing.tif',radarLookupRelative=lut.name)))
    subprocess.check_call([sys.argv[1],str(phase),'nearest'])
    nearest=next(d for d in root.glob('S1_GEO*') if d!=geo)
    for folder,method in [(nearest,"nearest"),(geo,"componentBilinear")]:
        for filename in ["geocoded_quality.json","geocoded.qsar"]:
            d=json.loads((folder/filename).read_text())
            assert d["phaseResampling"]==method and d["qualityMethod"]=="nearest" and d["processingHistory"][-1]["phaseResampling"]==method
    for key in ['conncomp','reason','mask','reliability','unw_phase']:
        file='S1_VV_'+key+'_geo.tif'
        a,b=[gdal.Open(str(d/file)).ReadAsArray() for d in [nearest,geo]]
        assert np.array_equal(b-a,delta) if key=='unw_phase' else np.array_equal(a,b)
    print('V648 comparison, filter quality and relative lookup PASS')
    assert qa['p99Rad']==.5 and qa['clusterCount']==0
    scope=json.loads(next(root.glob("S1_FLT*/filtered_quality.json")).read_text())["commonScope"]
    assert scope['pixels']==16384 and scope['residues']==0
    write(phase.name,10*x+0.*y,gdal.GDT_Float32)
    subprocess.check_call([sys.argv[1],str(phase),'geo'])
    test=next(d for d in root.glob('S1_GEO*') if d not in [nearest,geo])
    qa=json.loads((test/'geocoded_quality.json').read_text())['comparison']
    assert qa['clusterCount']==2 and qa['largestCluster']==63*127 and qa['p99Rad']==2.5
    print('V649 cluster, percentiles, common support and product copy PASS')
