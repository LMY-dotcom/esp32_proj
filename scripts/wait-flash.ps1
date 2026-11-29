# 等待 ESP32 串口出现后自动烧录并抓取串口日志。
# 用途：板子先拔掉、稍后再插上时，不必人工盯着端口。
# 用法：powershell -NoProfile -ExecutionPolicy Bypass -File scripts\wait-flash.ps1 [-Port COM4] [-GrabSeconds 40] [-TimeoutSec 1800]
param(
  [string]$Port = 'COM4',
  [int]$GrabSeconds = 40,
  [int]$TimeoutSec = 1800
)

$ErrorActionPreference = 'Stop'
$proj = Split-Path -Parent $PSScriptRoot
$pio = 'C:\.platformio\penv\Scripts\pio.exe'
$py = 'C:\.platformio\penv\Scripts\python.exe'
$grab = Join-Path $env:TEMP 'grab.py'
$env:PLATFORMIO_BUILD_DIR = 'C:\pio-build-esp32'

function Get-Ports { [System.IO.Ports.SerialPort]::GetPortNames() }

Write-Host "[wait] 等待 $Port 出现（最多 $TimeoutSec s）..."
$deadline = (Get-Date).AddSeconds($TimeoutSec)
while ((Get-Ports) -notcontains $Port) {
  if ((Get-Date) -gt $deadline) { Write-Host '[wait] 超时，未检测到串口'; exit 1 }
  Start-Sleep -Milliseconds 700
}
Write-Host "[wait] $Port 已出现"
Start-Sleep -Milliseconds 1200   # 等 CH343 枚举稳定

# 烧录（pio 只在固件过期时才重新编译）
Write-Host '[flash] 开始烧录...'
Push-Location $proj
# pio 会把进度写到 stderr；配合 $ErrorActionPreference='Stop' 与 2>&1 会误判成异常而中断，
# 所以这里只按退出码判断，不合并 stderr 流。
$prev = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
  & $pio run -t upload --upload-port $Port
  $rc = $LASTEXITCODE
} finally {
  $ErrorActionPreference = $prev
  Pop-Location
}
Write-Host "[flash] exit=$rc"
if ($rc -ne 0) { exit $rc }

# 烧录后 esptool 已复位，直接抓串口
Write-Host "[grab] 抓取串口 $GrabSeconds s ..."
Push-Location $proj
$ErrorActionPreference = 'Continue'
try {
  & $py $grab $Port $GrabSeconds
} finally {
  $ErrorActionPreference = $prev
  Pop-Location
}
Write-Host '[done]'