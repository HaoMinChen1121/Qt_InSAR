# python check650.py LOS_TEST_EXE [ASF_unw_phase.tif ASF_los_disp.tif]
from osgeo import gdal,osr
from pathlib import Path
import json,sys,tempfile,subprocess,numpy as np
gdal.UseExceptions()
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)
    sr=osr.SpatialReference();sr.ImportFromEPSG(32643)
    georef=(400000,80,0,4400000,0,-80)
    obs=dict(masterTime='2021-11-18T12:50:26Z',slaveTime='2021-11-30T12:50:25Z',wavelengthM=299792458/5405000000,order='master*conj(slave)',flatEarthRemoved=True,topographicPhaseRemoved=True)
    files=['S1_VV_'+k+'_geo.tif' for k in ['unw_phase','mask','reliability','conncomp']]
    def raster(i,data,shift=False):
        ds=gdal.GetDriverByName('GTiff').Create(str(p/files[i]),data.shape[1],data.shape[0],1,gdal.GDT_Byte if i else gdal.GDT_Float32)
        ds.SetProjection(sr.ExportToWkt());ds.SetGeoTransform(georef if not shift else (400080,*georef[1:]))
        ds.GetRasterBand(1).WriteArray(data)
    def run(rect,extra=(),fail=False):
        src=p/'geocoded.qsar'
        src.write_text(json.dumps(dict(productType='GeocodedPhase',observation=obs,bands=[dict(file=f) for f in files])))
        r=subprocess.run([sys.argv[1],str(src),*map(str,rect),*extra],capture_output=True)
        if fail:
            assert r.returncode==1,r;return
        assert r.returncode==0,r.stderr
        d=Path(r.stdout.decode().strip()).parent
        ref=gdal.Open(str(d/'S1_VV_los_reference.tif'))
        rb=ref.GetRasterBand(1)
        assert rb.GetStatistics(True,False)==[1,1,1,0]
        assert rb.GetNoDataValue()==0
        assert np.count_nonzero(rb.ReadAsArray())==json.loads((d/'displacement_quality.json').read_text())['referencePixels']
        return json.loads((d/'displacement_quality.json').read_text()),gdal.Open(str(d/'S1_VV_los_disp_mm.tif')).ReadAsArray()
    a=np.array([[0,2,2*np.pi,4,6,7,8,np.nan]])
    for i,data in enumerate([a,[[1,1,1,1,0,1,1,1]],[[5,5,5,4,5,1,4,5]],[[1,1,1,2,1,1,0,1]]]):raster(i,np.array(data))
    q,b=run((0,0,1,1))
    assert b[0,0]==0 and np.isclose(b[0,2],-500*obs['wavelengthM']) and np.isnan(b[0,3:]).all()
    assert run((0,0,2,1))[0]['referenceRad']==1
    run((0,0,4,1),fail=True);run((5,0,1,1),fail=True)
    obs['masterTime'],obs['slaveTime']=obs['slaveTime'],obs['masterTime']
    np.testing.assert_allclose(run((0,0,1,1))[1],-b,equal_nan=True)
    obs['masterTime'],obs['slaveTime']=obs['slaveTime'],obs['masterTime']
    for key,value in [('order','unknown'),('slaveTime',obs['masterTime']),('frequencyHz',1000),('topographicPhaseRemoved',False),('wavelengthM',0)]:
        saved=obs.copy()
        obs[key]=value
        run((0,0,1,1),fail=True)
        obs=saved
    raster(1,np.ones_like(a),True);run((0,0,1,1),fail=True)
    y,x=np.indices((7,9))
    k=-1000*obs['wavelengthM']/(4*np.pi)
    a=(3*x*.08+2*y*.08)/k
    for i,data in enumerate([a,np.ones_like(a),np.full_like(a,5),np.ones_like(a)]):raster(i,data)
    q,b=run((0,0,9,7))
    plane=q['plane']
    np.testing.assert_allclose([plane['eastMmKm'],plane['northMmKm'],plane['rSquared']],[3,-2,1],atol=1e-6)
    np.testing.assert_allclose([q['referenceStdMm'],q['referenceMadMm']],[b.std(),np.median(abs(b))],atol=1e-6)
    print('Plane and ROI statistics PASS')
    print('Sign, units, reverse pair, median, quality, disconnected ROI, grid PASS')
    if '--sparse' in sys.argv:
        a=np.ones((2891,3663),dtype=np.uint8)
        mask=a.copy()
        mask[1099:1102,849:879]=0
        mask[1102,849:852]=0
        for i,data in enumerate([a,mask,a*5,a]):raster(i,data)
        q,b=run((849,1099,30,30))
        assert q['referencePixels']==807
        print('Sparse ROI 807 / 10589733 PASS')
    elif len(sys.argv)==4:
        ds=gdal.Open(sys.argv[2]);a=ds.ReadAsArray()
        georef=ds.GetGeoTransform();sr=ds.GetSpatialRef().Clone()
        for i,data in enumerate([a,a!=0,np.full_like(a,5),a!=0]):raster(i,data)
        q,b=run((0,0,a.shape[1],a.shape[0]),sys.argv[2:])
        c=q['localMinusASF'];print(json.dumps(c,indent=2))
        assert c['rmsMm']<0.001 and abs(c['asfSlopeMmPerRad']-q['mmPerRad'])<0.001
