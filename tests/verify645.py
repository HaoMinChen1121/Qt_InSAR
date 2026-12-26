"""Run python verify645.py path/to/compare645_x with GDAL and NumPy."""
import sys,json
from pathlib import Path
from osgeo import gdal
import numpy as np
root=Path(sys.argv[1])
def read(path):
    return gdal.Open(str(path)).ReadAsArray()
fixed=read(root/'fixed.tif')==1
for row in json.loads((root/'comparison.json').read_text())['fixedComparison']:
    d=root/row['folder']
    q=json.loads((d/'quality.json').read_text())
    reason=read(d/'reason.tif')
    assert np.sum(reason>=5)==q['eligible']
    assert np.sum(reason==6)==q['snaphuPixels']
    assert np.array_equal(read(d/'raw.tif')!=-9999,reason>=5)
    assert np.array_equal(read(d/'snaphu.tif')!=-9999,reason==6)
    assert np.array_equal(read(d/'components.tif')!=0,reason==6)
    assert np.all(reason[fixed]==6)
    assert row['fixedSnaphuForest']['pixels']==fixed.sum()
    print(q['threshold'],fixed.sum(),q['network'])
