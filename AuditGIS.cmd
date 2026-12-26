@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoProfile -Command "$ErrorActionPreference='Stop';$r=Get-Content -Raw -Encoding UTF8 'dist\dll-sources.json'|ConvertFrom-Json;foreach($v in $r.PSObject.Properties){if($v.Name -match 'qt5|qgis|gdal|proj|qwk|saribbon|fftw|libssl|libcrypto|qwindows'){'PACK '+$v.Value;if($v.Value -match 'qgis-ltr-dev'){'CHECK DEV BUILD '+$v.Value}}};$proc=Get-Process -Name Qt_InSAR -ErrorAction SilentlyContinue;if(!$proc){'Please launch Qt_InSAR first'};foreach($app in $proc){'RUNNING '+$app.Path;$base=Split-Path $app.Path;foreach($mod in $app.Modules){if($mod.ModuleName -match '^(qt5|qgis|gdal|proj|qwk|saribbon|fftw|libssl|libcrypto|qwindows)'){'LOAD '+$mod.FileName+' '+$mod.FileVersionInfo.FileVersion;if((Test-Path (Join-Path $base 'qt-insar.portable')) -and !$mod.FileName.StartsWith(($base+'\'),[StringComparison]::OrdinalIgnoreCase)){'CHECK EXTERNAL '+$mod.FileName}}}}" > GIS_audit.txt 2>&1
type GIS_audit.txt
pause
