@echo off
setlocal
pushd "%~dp0" || (pause & exit /b 1)
echo Checking tools and building portable folder. Please wait...
set "PYTHONIOENCODING=utf-8"
py -3 -c "import sys;sys.exit(sys.version_info < (3,9))" >nul 2>&1
if errorlevel 1 goto python
py -3 -B -u PackAuto.py >PackPortable.log 2>&1
goto result
:python
python -B -u PackAuto.py >PackPortable.log 2>&1
:result
set "rc=%errorlevel%"
type PackPortable.log
if not "%rc%"=="0" echo FAILED. See PackPortable.log
popd
pause
exit /b %rc%
