"""Optional offline QA for map-grid products. Requires GDAL Python and NumPy."""
from pathlib import Path
import argparse
import json
import numpy as np
from osgeo import gdal

gdal.UseExceptions()
TAU = 2*np.pi


def wrap(a):
    return np.arctan2(np.sin(a), np.cos(a))


def stats(d):
    if not d.size:
        return dict(n=0)
    z = np.exp(1j*d.astype('d')).mean()
    result = dict(n=int(d.size), resultant=float(abs(z)), rawRmseRad=float(np.sqrt(np.mean(d**2))))
    if abs(z) > 1e-6:
        v = wrap(d-np.angle(z))
        result.update(biasRad=float(np.angle(z)), centeredRmseRad=float(np.sqrt(np.mean(v**2))),
                      centeredAbsP95Rad=float(np.percentile(abs(v),95)))
    return result


def trend(phase, valid, gt, dem=None):
    # Bound the fit size, retaining full geographic coverage.
    stride = max(1, int(np.ceil(np.sqrt(phase.size/400000))))
    y,x = np.where(valid[::stride,::stride])
    x,y = x*stride,y*stride
    if dem is not None:
        ok=np.isfinite(dem[y,x])
        x,y=x[ok],y[ok]
    if len(x)<30:
        return dict(status='insufficient support',samples=int(len(x)))
    X=((x-x.mean())*gt[1]+(y-y.mean())*gt[2])/1000
    Y=((x-x.mean())*gt[4]+(y-y.mean())*gt[5])/1000
    A=np.column_stack([np.ones(len(X)),X,Y])
    z=phase[y,x].astype(float)
    def residual(v):
        coef,_,rank,_=np.linalg.lstsq(A,v,rcond=None)
        if rank<3:
            raise ValueError('Degenerate fit geometry')
        return coef,v-A@coef
    coef,r=residual(z)
    info=dict(samples=int(len(x)),stride=stride,eastRadKm=float(coef[1]),northRadKm=float(coef[2]),
              beforeStdRad=float(z.std()),afterStdRad=float(r.std()))
    if dem is not None:
        _,h=residual(dem[y,x].astype(float))
        if r.std()>1e-8 and h.std()>1e-6:
            info.update(partialPearson=float(np.corrcoef(r,h)[0,1]),radPerMetre=float(h@r/(h@h)))
    return info


def run(a):
    base='S1_'+a.pol+'_'
    geo=a.ifg/'geocoded' if (a.ifg/'geocoded').is_dir() else a.ifg
    source=geo/(base+'wrapped_phase.tif')
    ref=gdal.Open(str(source))
    w,h=ref.RasterXSize,ref.RasterYSize
    gt=ref.GetGeoTransform()
    crs=ref.GetSpatialRef()
    if not crs or not crs.IsProjected() or abs(crs.GetLinearUnits()-1)>1e-8:
        raise ValueError('Expected a projected map grid in metres')
    a.out.mkdir(parents=True,exist_ok=False)
    report=dict(version='6.4.2',sign='local minus ASF',inputs=[],polarization=a.pol,
                highQualityMin=a.threshold)
    def read(path, external=False):
        ds=gdal.Open(str(path))
        if ds.RasterCount!=1 or not ds.GetSpatialRef():
            raise ValueError(f'Expected a georeferenced single band: {path}')
        same=(ds.RasterXSize==w and ds.RasterYSize==h and crs.IsSame(ds.GetSpatialRef())
              and np.allclose(gt,ds.GetGeoTransform(),atol=1e-7,rtol=0))
        report['inputs'].append(dict(path=str(path),grid='native' if same else 'nearest'))
        if not same:
            if not a.nearest or not external:
                raise ValueError(f'Grid mismatch: {path}. Check products or explicitly select --nearest for external data.')
            dst=gdal.GetDriverByName('MEM').Create('',w,h,1,gdal.GDT_Float32)
            dst.SetProjection(ref.GetProjection())
            dst.SetGeoTransform(gt)
            dst.GetRasterBand(1).SetNoDataValue(-9999)
            dst.GetRasterBand(1).Fill(-9999)
            gdal.ReprojectImage(ds,dst,None,None,gdal.GRA_NearestNeighbour)
            ds=dst
        band=ds.GetRasterBand(1)
        v=band.ReadAsArray().astype('f')
        v[band.GetMaskBand().ReadAsArray()==0]=np.nan
        v[~np.isfinite(v)]=np.nan
        return v
    def save(name,v):
        d=gdal.GetDriverByName('GTiff').Create(str(a.out/(name+'.tif')),w,h,1,gdal.GDT_Float32,
                                              options=['COMPRESS=DEFLATE','PREDICTOR=3'])
        d.SetProjection(ref.GetProjection())
        d.SetGeoTransform(gt)
        band=d.GetRasterBand(1)
        band.SetNoDataValue(-9999)
        band.WriteArray(np.where(np.isfinite(v),v,-9999))
        d.FlushCache()
    p=read(source)
    c=read(geo/(base+'coherence.tif'))
    high=(c>=a.threshold)&(c<=1)
    valid=(abs(p)<=np.pi+1e-5)&(c>=0)&(c<=1)
    mask=geo/(base+'validity.tif')
    if mask.exists():
        valid &= read(mask)==1
    if a.asf:
        b=read(a.asf, external=True)
        valid &= abs(b)<=np.pi+1e-5
        if a.corr:
            corr=read(a.corr, external=True)
            valid &= (corr>=0)&(corr<=1)
            high &= corr>=a.threshold
        if not valid.any():
            raise ValueError('No common phase pixels')
        delta=wrap(p-b)
        delta[~valid]=np.nan
        report['all']=stats(delta[valid])
        report['high']=stats(delta[valid&high])
        report['oppositeSignHigh']=stats(wrap((p+b)[valid&high]))
        save('phase_delta_rad',delta)
        if 'biasRad' in report['high']:
            save('phase_centered_rad',wrap(delta-report['high']['biasRad']))
    if a.unw:
        u=read(a.unw)
        um=a.unw.with_name(base+'mask.tif')
        keep=np.isfinite(u)&(c>=a.threshold)&(c<=1)
        if um.exists():
            keep &= read(um)==1
        dem=read(a.dem, external=True) if a.dem else None
        report['unwrappedTrend']=trend(u,keep,gt,dem)
        if a.asf_unw:
            v=read(a.asf_unw, external=True)
            ok=keep&valid&high&np.isfinite(v)
            if not ok.any():
                raise ValueError('No shared reliable unwrapped pixels')
            d=u-v
            d[~ok]=np.nan
            offset=float(np.median(d[ok]))
            d-=offset
            k=np.rint(d/TAU)
            save('unwrapped_delta_rad',d)
            save('nearest_cycle_difference',k)
            report['unwrappedDifference']=dict(n=int(ok.sum()),medianRemovedRad=offset,
                nonzeroCycles=int((k[ok]!=0).sum()),trend=trend(d,ok,gt,dem))
    if a.reg:
        reg=json.loads(a.reg.read_text(encoding='utf-8-sig'))
        meta=json.loads((a.ifg/'ifg_geometry.json').read_text(encoding='utf-8-sig'))
        g=next(m for m in meta['products'] if m['polarization']==a.pol)
        for role in ('masterOrbit','slaveOrbit'):
            sha=reg[role].get('sha256')
            if not sha or sha!=g[role+'Audit'].get('sha256'):
                raise ValueError('Orbit identity mismatch or missing hash')
        owner=gdal.Open(str(a.ifg/g['radarOwner'])).ReadAsArray()
        if owner.shape!=(g['radarHeight'],g['radarWidth']):
            raise ValueError('Owner dimensions')
        idx=np.nan_to_num(read(a.ifg/g['radarLookup'])).astype('i')
        if idx.min()<0 or idx.max()>owner.size:
            raise ValueError('Radar lookup outside grid')
        ids=np.r_[0,owner.ravel()][idx]
        save('map_owner',np.where(ids>0,ids,np.nan))
        rows=[]
        for pair in reg['pairs']:
            if pair['polarization']!=a.pol:
                continue
            loop=pair['esdLoop']
            for burst in pair['postBurstOffsets']:
                n=burst['burst']
                key=int(pair['subSwath'][-1])*100+n
                ok=(ids==key)&valid&high
                rows.append(dict(owner=key,localWarning=n in pair['offsetTrends']['localWarnings'],
                    timingSeams=[s['seam'] for s in loop['geometryContinuity']
                                 if s['status']!='OK' and n in (s['seam'],s['seam']+1)],
                    rangeMedian=burst.get('rangePx',{}).get('median'),
                    azimuthMedian=burst.get('azimuthPx',{}).get('median'),
                    phaseDifference=stats(delta[ok])))
        report['byBurst']=rows
    (a.out/'phase_quality.json').write_text(json.dumps(report,indent=2,allow_nan=False,ensure_ascii=False),encoding='utf8')


if __name__=='__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    for k in ('ifg','out','asf','corr','unw','asf-unw','dem','reg'):
        cli.add_argument('--'+k,type=Path,required=k in ('ifg','out'))
    cli.add_argument('--nearest',action='store_true')
    cli.add_argument('--pol',choices=['VV','VH'],default='VV')
    cli.add_argument('--threshold',type=float,default=.6)
    a=cli.parse_args()
    if not 0<=a.threshold<=1 or not (a.asf or a.unw) or ((a.reg or a.corr) and not a.asf) or ((a.asf_unw or a.dem) and not a.unw):
        cli.error('Require --asf or --unw. --reg/--corr require --asf. --dem/--asf-unw require --unw.')
    run(a)
