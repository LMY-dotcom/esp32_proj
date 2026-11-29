@echo off
REM Build + upload firmware with the same UTF-8 / ASCII-build-dir workarounds
REM as build-utf8.bat. Fails fast when the given COM port does not exist,
REM because esptool otherwise keeps retrying for a very long time.
REM Usage: flash-utf8.bat [COM port] [build_dir]
chcp 65001 >nul
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8

if "%~1"=="" (set "PORT=COM4") else (set "PORT=%~1")
if "%~2"=="" (set "OUTDIR=C:\pio-build-esp32") else (set "OUTDIR=%~2")
set PLATFORMIO_BUILD_DIR=%OUTDIR%

powershell -NoProfile -Command "if ([System.IO.Ports.SerialPort]::GetPortNames() -notcontains '%PORT%') { Write-Host '[ERROR] %PORT% not found. Available:'; [System.IO.Ports.SerialPort]::GetPortNames(); exit 1 }"
if errorlevel 1 exit /b 1

set "PROJ=%~dp0.."
pushd "%PROJ%"

set PIO=C:\.platformio\penv\Scripts\pio.exe
if not exist "%PIO%" (
    echo [ERROR] PlatformIO not found: %PIO%
    popd
    exit /b 1
)

"%PIO%" run -t upload --upload-port %PORT%
set RC=%ERRORLEVEL%
echo EXITCODE=%RC%
popd
exit /b %RC%