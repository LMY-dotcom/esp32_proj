@echo off
REM Build firmware, working around two local Windows issues:
REM   1. Project path contains non-ASCII chars -> ld.exe "cannot open map file";
REM      keep PLATFORMIO_BUILD_DIR on a pure ASCII path.
REM   2. pio progress-bar char U+2591 breaks the GBK console -> force UTF-8.
REM Usage: build-utf8.bat [build_dir]
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8

if "%~1"=="" (set "OUTDIR=C:\pio-build-esp32") else (set "OUTDIR=%~1")
set PLATFORMIO_BUILD_DIR=%OUTDIR%

set "PROJ=%~dp0.."
pushd "%PROJ%"

set PIO=C:\.platformio\penv\Scripts\pio.exe
if not exist "%PIO%" (
    echo [ERROR] PlatformIO not found: %PIO%
    popd
    exit /b 1
)

"%PIO%" run
set RC=%ERRORLEVEL%
echo EXITCODE=%RC%
popd
exit /b %RC%