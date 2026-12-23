"""Optional external solver smoke test. Usage: python snaphu642.py path/to/snaphu"""
import numpy as np
import subprocess,sys,tempfile,pathlib
y,x=np.indices((128,192))
truth=.19*x-.13*y+6*np.exp(-((x-60)**2+(y-70)**2)/290.)
with tempfile.TemporaryDirectory() as d:
    folder=pathlib.Path(d)
    np.angle(np.exp(1j*truth)).astype('f').tofile(folder/'input')
    np.full(truth.shape,.85,'f').tofile(folder/'corr')
    for init in ['MST','MCF']:
        (folder/'cfg').write_text('STATCOSTMODE DEFO\nINITMETHOD '+init+'\nINFILEFORMAT FLOAT_DATA\nCORRFILEFORMAT FLOAT_DATA\nOUTFILEFORMAT FLOAT_DATA\n')
        subprocess.run([str(pathlib.Path(sys.argv[1]).resolve()),'input','192','-f','cfg','-c','corr','-o','out'],cwd=d,check=True,timeout=120)
        delta=np.fromfile(folder/'out','f').reshape(truth.shape)-truth
        err=np.max(abs(delta-np.median(delta)))
        print(init,'maximum error after removing constant',err)
        assert err<1e-4
