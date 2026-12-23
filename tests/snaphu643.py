"""Usage: python snaphu643.py path/to/snaphu path/to/forest643 [geocoded_dir]"""
import numpy as np
from pathlib import Path
import tempfile,subprocess,sys
y,x=np.indices((192,192))
snaphu,forest=map(lambda s:str(Path(s).resolve()),sys.argv[1:3])
def compare(tag,phi,corr,mask,truth,concentration):
    with tempfile.TemporaryDirectory() as name:
        d=Path(name)
        np.where(mask,phi,0).astype('f').tofile(d/'input')
        np.where(mask,corr,0).astype('f').tofile(d/'corr')
        np.where(mask,corr*concentration,0).astype('f').tofile(d/'weights')
        mask.astype('int8').tofile(d/'mask')
        subprocess.run([forest],cwd=d,check=True)
        read=lambda fn: np.fromfile(d/fn,'f').reshape(x.shape)
        main=read('forest')
        use=mask & (main!=-9999)
        for method in ['forest','MST','MCF']:
            if method!='forest':
                (d/'cfg').write_text('STATCOSTMODE DEFO\nINITMETHOD '+method+
                '\nINFILEFORMAT FLOAT_DATA\nCORRFILEFORMAT FLOAT_DATA\nOUTFILEFORMAT FLOAT_DATA\nBYTEMASKFILE mask\n')
                res=subprocess.run([snaphu,'input','192','-c','corr','-f','cfg','-o','out'],
                    cwd=d,check=True,timeout=180,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
                if b'WARNING' in res.stdout:print(method,'warning', [l for l in res.stdout.splitlines() if b'WARNING' in l][:2],file=sys.stderr)
            result=main if method=='forest' else read('out')
            delta=(result-(truth if truth is not None else main))[use]
            assert np.isfinite(delta).all() and delta.size>0
            delta-=np.median(delta)
            print(tag,method,delta.size,int((abs(delta)>np.pi).sum()),float(np.sqrt(np.mean(delta**2))),sep=',')
print('case,method,pixels,absDeltaOverPi,rmseRad')
truth=.27*x-.13*y+60*np.exp(-((x-100)**2+(y-80)**2)/510.)
corr=np.where(abs(x-80)<9,.62,.9)
mask=((x-130)**2+(y-80)**2>17**2)&((x-55)**2+(y-125)**2>11**2)
for seed in (12,43,57):
    obs=truth+np.random.default_rng(seed).normal(size=x.shape)*2*(1-corr)
    compare('synthetic'+str(seed),np.angle(np.exp(1j*obs)),corr,mask,truth,1)
if len(sys.argv)>3:
    from osgeo import gdal
    gdal.UseExceptions()
    def read(kind):
        return gdal.Open(str(Path(sys.argv[3])/('S1_VV_'+kind+'.tif'))).ReadAsArray(1450,720,192,192)
    p,c,k=map(read,('wrapped_phase','coherence','corr'))
    compare('real_vs_forest',p,c,(abs(p)<=3.141594)&(c>=.6)&(k>=.8),None,k)
