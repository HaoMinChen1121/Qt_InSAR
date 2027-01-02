@echo off
setlocal
cd /d "%~dp0"
set "NV=F:\GPU_CUDA\bin\nvcc.exe"
if not exist "%NV%" set "NV=%CUDA_PATH%\bin\nvcc.exe"
"%NV%" -O3 -arch=sm_89 --shared --cudart static Phase.cu -o QsarCuda.dll
exit /b %errorlevel%
