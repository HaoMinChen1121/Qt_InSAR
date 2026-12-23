"""Synthetic geocoded test with known slope, elevation, offsets and one cycle slip."""
import json,sys,tempfile
from pathlib import Path
from argparse import Namespace
import numpy as np
from osgeo import gdal,osr
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from phase_audit import run

with tempfile.TemporaryDirectory() as td:
    root=Path(td)
    y,x=np.indices((100,120))
    crs=osr.SpatialReference()
    crs.ImportFromEPSG(32643)
    def save(name,val):
        ds=gdal.GetDriverByName('GTiff').Create(str(root/name),120,100,1,gdal.GDT_Float32)
        ds.SetGeoTransform((400000,80,0,4500000,0,-80))
        ds.SetProjection(crs.ExportToWkt())
        ds.GetRasterBand(1).WriteArray(val)
        return root/name
    z=(x-59.5)**2+(y-49.5)**2
    u=x*.08*.12+y*.08*.02+z*.003
    b=np.angle(np.exp(1j*u))
    save('S1_VV_wrapped_phase.tif',np.angle(np.exp(1j*(b+.2))))
    save('S1_VV_coherence.tif',x*0+.9)
    save('look.tif',1+y*120+x)
    save('own.tif',101+(x>=60))
    reg={'masterOrbit':{'sha256':'a'},'slaveOrbit':{'sha256':'b'},'pairs':[{
        'polarization':'VV','subSwath':'IW1','esdLoop':{'geometryContinuity':[]},
        'offsetTrends':{'localWarnings':[2]},'postBurstOffsets':[{'burst':1},{'burst':2}]}]}
    meta=dict(polarization='VV',radarOwner='own.tif',radarLookup='look.tif',radarWidth=120,radarHeight=100,
              masterOrbitAudit=reg['masterOrbit'],slaveOrbitAudit=reg['slaveOrbit'])
    (root/'ifg_geometry.json').write_text(json.dumps(dict(products=[meta])))
    (root/'reg.json').write_text(json.dumps(reg))
    v=u.copy()
    v[20:30,50:70]+=2*np.pi
    args=Namespace(ifg=root,pol='VV',out=root/'qa',asf=save('asf.tif',b),unw=save('u.tif',u),
                   asf_unw=save('v.tif',v),threshold=.6,dem=save('dem.tif',z),reg=root/'reg.json',
                   nearest=False,corr=None)
    run(args)
    r=json.loads((args.out/'phase_quality.json').read_text())
    assert abs(r['high']['biasRad']-.2)<1e-6
    assert r['unwrappedDifference']['nonzeroCycles']==200
    assert r['byBurst'][1]['localWarning'] and r['byBurst'][1]['phaseDifference']['n']==6000
    assert abs(r['unwrappedTrend']['radPerMetre']-.003)<1e-7
    assert abs(r['unwrappedTrend']['eastRadKm']-.12)<1e-6
    assert abs(r['unwrappedTrend']['northRadKm']+.02)<1e-6
    ds=gdal.Open(str(args.asf),gdal.GA_Update)
    ds.SetGeoTransform((400080,80,0,4500000,0,-80))
    ds=None
    args.out=root/'mismatch'
    try:
        run(args)
    except ValueError as e:
        assert 'Grid mismatch' in str(e)
    else:
        raise AssertionError('unmatched grid accepted')
    args.nearest=True
    args.out=root/'nearest'
    run(args)
    assert json.loads((args.out/'phase_quality.json').read_text())['all']['n']==11900
    print('PASS')
