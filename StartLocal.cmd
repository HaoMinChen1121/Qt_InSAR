@echo off
setlocal
cd /d "%~dp0"
if not defined INSAR_GIS set "INSAR_GIS=E:\GIS_QT"
if not defined INSAR_RIBBON set "INSAR_RIBBON=F:\SARibbon\bin_qt5.15.13_MSVC_x64\bin"
if not defined INSAR_VCPKG set "INSAR_VCPKG=F:\vcpkg\installed\x64-windows\bin"
set "QGIS_PREFIX_PATH=%INSAR_GIS%\apps\qgis-ltr"
set "QGIS_PLUGINPATH="
set "QT_PLUGIN_PATH=%INSAR_GIS%\apps\Qt5\plugins"
set "QT_QPA_PLATFORM_PLUGIN_PATH=%QT_PLUGIN_PATH%\platforms"
set "PROJ_DATA=%INSAR_GIS%\share\proj"
set "PROJ_LIB=%PROJ_DATA%"
if not defined INSAR_GDAL_DATA set "INSAR_GDAL_DATA=%INSAR_GIS%\apps\gdal\share\gdal"
if exist "%INSAR_GDAL_DATA%\" set "GDAL_DATA=%INSAR_GDAL_DATA%"
set "GDAL_DRIVER_PATH=disable"
set "PATH=%INSAR_GIS%\apps\Qt5\bin;%QGIS_PREFIX_PATH%\bin;%INSAR_GIS%\bin;%INSAR_RIBBON%;%INSAR_VCPKG%;%SystemRoot%\System32;%SystemRoot%"
cd /d "%~dp0x64\Release" || exit /b 1
for %%F in (Qt_InSAR.exe SARibbonBar.dll Qt5Widgets.dll qgis_gui.dll) do (
  where %%F || (echo Missing %%F & pause & exit /b 1)
)
start "" "%CD%\Qt_InSAR.exe" --console
