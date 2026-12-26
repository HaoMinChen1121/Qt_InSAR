import os, sys, shutil, tempfile, subprocess, json
from pathlib import Path

def find_tool():
    roots=[Path(r'F:\CSU_VS\Visual Studio 2022\Enterprise')]
    vs=Path(os.environ.get('ProgramFiles(x86)',r'C:\Program Files (x86)'))/'Microsoft Visual Studio/Installer/vswhere.exe'
    if vs.is_file():
        result=subprocess.run([str(vs),'-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath','-utf8'],capture_output=True)
        roots.extend(Path(x) for x in result.stdout.decode('utf-8-sig').splitlines() if x.strip())
    for root in roots:
        for tool in sorted(root.glob('VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe'),reverse=True):
            return tool
    tool=shutil.which('dumpbin.exe')
    if tool:return Path(tool)
    raise RuntimeError('Cannot locate dumpbin.exe. Run from VS2022 Developer Command Prompt.')

def package(p):
    parent=p.BASE/'dist'
    parent.mkdir(exist_ok=True)
    for i in range(10000):
        target=parent/('Qt_InSAR_6.4.9.2_x64'+('_%03d'%i if i else ''))
        if not target.exists():break
    else:raise RuntimeError('No free output directory')
    with tempfile.TemporaryDirectory(dir=parent) as temp:
        folder=Path(temp)/target.name
        sources=p.build(folder)
        report=Path(temp)/'sources.json'
        report.write_text(json.dumps(sources,indent=2),encoding='utf8')
        folder.rename(target)
        report.replace(parent/'dll-sources.json')
    return target

if __name__=='__main__':
    print('Python:',sys.executable,sys.version)
    print('Project:',Path.cwd())
    if sys.version_info<(3,9):raise RuntimeError('Python 3.9+ required')
    import portable as p
    for exe in ['Qt_InSAR.exe','snaphu.exe']:
        if not (p.BUILD/exe).is_file():raise FileNotFoundError(p.BUILD/exe)
    tool=find_tool()
    print('Tool:',tool)
    os.environ['PATH']=str(tool.parent)+os.pathsep+os.environ.get('PATH','')
    target=package(p)
    print('Ready for Windows verification:',target)
    os.startfile(str(target))
