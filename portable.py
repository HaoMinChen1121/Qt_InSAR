"""Run with VS2022 x64 Native Tools, Python 3.9+. Build-time only."""
import os, re, shutil, subprocess, tempfile, json, struct
from pathlib import Path

BASE = Path(__file__).resolve().parent
BUILD = BASE/'x64/Release'
GIS = Path(os.getenv('INSAR_GIS', r'E:\GIS_QT'))
RIBBON = Path(os.getenv('INSAR_RIBBON', r'F:\SARibbon\bin_qt5.15.13_MSVC_x64\bin'))
VCPKG = Path(os.getenv('INSAR_VCPKG', r'F:\vcpkg\installed\x64-windows\bin'))
QGIS = GIS/'apps/qgis-ltr'
QT = GIS/'apps/Qt5'
SYSTEM = Path(os.getenv('SystemRoot',r'C:\Windows'))/'System32'

def dependencies(path):
    with path.open('rb') as f:
        f.seek(60)
        f.seek(struct.unpack('<I',f.read(4))[0])
        if f.read(6)!=b'PE\0\0\x64\x86':
            raise ValueError('Expected x64 PE: '+str(path))
    data = subprocess.check_output(['dumpbin','/nologo','/dependents',str(path)])
    return re.findall(r'(?im)^[ \t]+([^\\/: \t\r\n]+\.dll)[ \t]*\r?$',data.decode('latin1'))

def build(out):
    queue = []
    sources = {}
    def copy(src,rel):
        dst = out/rel
        key = str(rel).lower()
        if key in sources:
            return
        dst.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(src,dst)
        sources[key]=str(src)
        queue.append(dst)
    def lookup(name):
        low=name.lower()
        folders=[QT/'bin',GIS/'bin',QGIS/'bin',RIBBON,VCPKG]
        if low.startswith('qt5'): folders=[QT/'bin',GIS/'bin']
        if low.startswith('qgis_'): folders=[QGIS/'bin']
        if low.startswith(('saribbon','qwk')): folders=[RIBBON]
        return next((d/name for d in folders if (d/name).is_file()),None)

    for exe in ['Qt_InSAR.exe','snaphu.exe']:
        copy(BUILD/exe,exe)
    for folder in ['resources','svg','i18n']:
        src=QGIS/folder
        if folder=='resources' or src.is_dir():
            shutil.copytree(src,out/'apps/qgis-ltr'/folder)
    for folder in ['proj','gdal']:
        shutil.copytree(GIS/'share'/folder,out/'share'/folder)
    if not (out/'share/proj/proj.db').exists(): raise FileNotFoundError('proj.db')
    (out/'apps/qgis-ltr/plugins').mkdir(exist_ok=True)
    for file in (QGIS/'plugins').glob('*.dll'):
        if any(k in file.name.lower() for k in ['provider_gdal','provider_ogr','provider_wms','provider_delimitedtext']):
            copy(file,Path('apps/qgis-ltr/plugins')/file.name)
    for file in ['platforms/qwindows.dll','imageformats/qsvg.dll','iconengines/qsvgicon.dll',
                 'imageformats/qjpeg.dll','styles/qwindowsvistastyle.dll','sqldrivers/qsqlite.dll']:
        src=QT/'plugins'/file
        if src.exists() or file.startswith(('platforms','iconengines','imageformats/qsvg')):
            copy(src,Path('plugins')/file)
    for name in ['libssl-3-x64.dll','libcrypto-3-x64.dll','libssl-1_1-x64.dll',
                 'libcrypto-1_1-x64.dll','libssl-3.dll','libcrypto-3.dll']:
        src=lookup(name)
        if src: copy(src,name)
    missing=set()
    while queue:
        file=queue.pop()
        for name in dependencies(file):
            low=name.lower()
            if low in sources or low.startswith(('api-ms-','ext-ms-')): continue
            if (SYSTEM/name).is_file() and not low.startswith(('qt5','qgis','saribbon','qwk','gdal','proj','libssl','libcrypto','fftw')):
                continue
            src=lookup(name)
            if src: copy(src,name)
            else: missing.add(file.name+' -> '+name)
    for name in ['Qt5Core.dll','Qt5Widgets.dll','qgis_core.dll','qgis_gui.dll','SARibbonBar.dll']:
        if name.lower() not in sources: missing.add(name)
    if missing: raise RuntimeError('Unresolved DLLs:\n'+'\n'.join(sorted(missing)))
    if not any(k.startswith('libssl') for k in sources): print('WARNING: verify Qt TLS support before online use')
    (out/'qt.conf').write_text('[Paths]\nPrefix=.\nPlugins=plugins\n',encoding='ascii')
    (out/'qt-insar.portable').touch()
    (out/'Verify.cmd').write_text('@echo off\nsetlocal\ncd /d "%~dp0"\nset "PATH=%CD%;%SystemRoot%\\System32;%SystemRoot%"\nstart "" /wait Qt_InSAR.exe\necho Exit %errorlevel%\npause\n',encoding='ascii')
    return sources

if __name__=='__main__':
    if os.name!='nt': raise SystemExit('Windows x64 required')
    parent=BASE/'dist'
    parent.mkdir(exist_ok=True)
    target=parent/'Qt_InSAR_6.4.9.1_x64'
    if target.exists(): raise FileExistsError('Rename existing output first: '+str(target))
    with tempfile.TemporaryDirectory(dir=parent) as temp:
        folder=Path(temp)/target.name
        sources=build(folder)
        (parent/'dll-sources.json').write_text(json.dumps(sources,indent=2),encoding='utf8')
        folder.rename(target)
    print('Ready for Windows verification:',target)
