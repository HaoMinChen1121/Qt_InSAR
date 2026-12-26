@echo off
setlocal
cd /d "%~dp0"
where dumpbin >nul 2>&1 || (
  echo Run PackPortable.cmd in the VS2022 x64 Native Tools Command Prompt.
  pause
  exit /b 1
)
where py >nul 2>&1
if errorlevel 1 (
  python portable.py
) else (
  py -3 portable.py
)
if errorlevel 1 (
  echo Packaging failed. Check the paths above.
  pause
  exit /b 1
)
pause
