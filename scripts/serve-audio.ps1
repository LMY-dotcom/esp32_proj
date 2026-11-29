<#
.SYNOPSIS
    在 PC 上启动本地 HTTP 音频服务，供 ESP32-S3 下载 MP3。

.DESCRIPTION
    固件首选从 http://192.168.137.1:8000/song{1,2,3}.mp3 拉流。
    用纯 HTTP + 固定长度文件，可绕开两种校园网限制：
      - Portal 网页认证（板子拿不到数据，只收到登录页）
      - 嵌入式 TLS 握手被拦截（HTTPS 音频源全部失败）
    固定长度文件还能让播放列表依据 EOF 正常切歌。

.PARAMETER Root
    MP3 所在目录，默认 scripts\..\audio

.PARAMETER Port
    监听端口，默认 8000（需与 src/main.cpp 的 kPlaylist 一致）

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts\serve-audio.ps1
#>
[CmdletBinding()]
param(
    [string]$Root,
    [int]$Port = 8000
)

$ErrorActionPreference = 'Stop'

if (-not $Root) {
    $Root = Join-Path (Split-Path -Parent $PSScriptRoot) 'audio'
}

if (-not (Test-Path $Root)) {
    New-Item -ItemType Directory -Force -Path $Root | Out-Null
}

# audio/*.mp3 不入库（体积大），缺失时自动下载示例曲目。
# 音源为 SoundHelix 的免版权示例音乐，PC 侧 HTTPS 可正常访问。
$samples = @{
    'song1.mp3' = 'https://www.soundhelix.com/examples/mp3/SoundHelix-Song-1.mp3'
    'song2.mp3' = 'https://www.soundhelix.com/examples/mp3/SoundHelix-Song-2.mp3'
    'song3.mp3' = 'https://www.soundhelix.com/examples/mp3/SoundHelix-Song-3.mp3'
}

foreach ($name in $samples.Keys) {
    $file = Join-Path $Root $name
    if ((Test-Path $file) -and ((Get-Item $file).Length -gt 100KB)) { continue }
    Write-Host "下载示例曲目 $name ..."
    curl.exe -sS -L --max-time 300 -o $file $samples[$name]
    if (-not (Test-Path $file)) { throw "下载失败: $name" }
    Write-Host ("  完成 {0:N0} 字节" -f (Get-Item $file).Length)
}

$bindIp = '192.168.137.1'
$listener = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
    Where-Object { $_.IPAddress -eq $bindIp }
if (-not $listener) {
    Write-Warning "$bindIp 不存在，移动热点可能没开。板子将连不上本服务。"
    Write-Warning '先执行: scripts\hotspot.ps1 -Action on'
}

# 优先用 PlatformIO 自带的 Python（系统 python 可能缺依赖）
$python = 'C:\.platformio\penv\Scripts\python.exe'
if (-not (Test-Path $python)) { $python = 'python' }

$server = Join-Path $PSScriptRoot 'serve_audio.py'
if (-not (Test-Path $server)) { throw "找不到服务实现: $server" }

Write-Host "服务目录: $Root"
Write-Host "监听地址: http://${bindIp}:$Port/  (Ctrl+C 停止)"
Write-Host '按端口需要允许防火墙入站；热点网段首次监听时系统可能弹窗询问。'

$env:PYTHONUTF8 = '1'
# ThreadingHTTPServer + HTTP/1.1 + Range 支持，见 serve_audio.py 头部说明
& $python $server --root $Root --port $Port --bind 0.0.0.0 --verbose