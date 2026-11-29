<#
.SYNOPSIS
    开启 / 查询 / 关闭 Windows 移动热点（板子靠它上网）。

.DESCRIPTION
    校园网 nuaawifi-2.4g 是 Portal 网页认证，ESP32 拿不到数据，只会收到 3185 字节的登录页。
    所以让板子连 PC 的移动热点，出口由已通过认证的 PC 提供（ICS NAT）。
    热点网卡固定为 192.168.137.1，板子会拿到 192.168.137.x。

    SSID 用 ASCII，避免 ESP32 侧处理中文字符编码。

.PARAMETER Action
    on（默认）| status | off

.PARAMETER Ssid
    热点名称，默认 esp32-link

.PARAMETER Passphrase
    热点密码，至少 8 位，默认 esp32test123

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts\hotspot.ps1 -Action on

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts\hotspot.ps1 -Action status
#>
[CmdletBinding()]
param(
    [ValidateSet('on', 'off', 'status')]
    [string]$Action = 'on',
    [string]$Ssid = 'esp32-link',
    [string]$Passphrase = 'esp32test123'
)

$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Runtime.WindowsRuntime

# WinRT 的 IAsyncOperation<T> / IAsyncAction 在 PowerShell 里不能直接 await，
# 需要先转成 .NET Task。
$asTaskGeneric = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and
        $_.GetParameters().Count -eq 1 -and
        $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
    })[0]

$asTaskAction = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and
        $_.GetParameters().Count -eq 1 -and
        $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction'
    })[0]

function Wait-Operation {
    param($Operation, [Type]$ResultType)
    $m = $asTaskGeneric.MakeGenericMethod($ResultType)
    $t = $m.Invoke($null, @($Operation))
    $t.Wait(-1) | Out-Null
    $t.Result
}

function Wait-Action {
    param($Action)
    $t = $asTaskAction.Invoke($null, @($Action))
    $t.Wait(-1) | Out-Null
}

# 触发 WinRT 类型投影
$null = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager, Windows.Networking.NetworkOperators, ContentType = WindowsRuntime]
$null = [Windows.Networking.Connectivity.NetworkInformation, Windows.Networking.Connectivity, ContentType = WindowsRuntime]

$profile = [Windows.Networking.Connectivity.NetworkInformation]::GetInternetConnectionProfile()
if (-not $profile) {
    throw '没有可用的 Internet 连接，先把 PC 自己连上网（含 Portal 认证）。'
}
Write-Host "上游连接: $($profile.ProfileName)"

$tm = [Windows.Networking.NetworkOperators.NetworkOperatorTetheringManager]::CreateFromConnectionProfile($profile)
Write-Host "当前状态: $($tm.TetheringOperationalState)"

switch ($Action) {
    'status' {
        $cfg = $tm.GetCurrentAccessPointConfiguration()
        Write-Host "SSID   : $($cfg.Ssid)"
        Write-Host "密码   : $($cfg.Passphrase)"
        Write-Host "客户端 : $($tm.ClientCount)"
    }

    'on' {
        if ($tm.TetheringOperationalState -ne 'On') {
            $cfg = $tm.GetCurrentAccessPointConfiguration()
            $cfg.Ssid = $Ssid
            $cfg.Passphrase = $Passphrase
            # ConfigureAccessPointAsync 只支持在热点关闭时设置
            Wait-Action ($tm.ConfigureAccessPointAsync($cfg))
            $res = Wait-Operation ($tm.StartTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
            Write-Host "启动结果: $($res.Status)"
        }
        else {
            # 热点已开时不能改配置，只能报告当前值
            Write-Host '热点已开启，如需改 SSID / 密码请先 -Action off'
        }

        $cfg = $tm.GetCurrentAccessPointConfiguration()
        Write-Host "SSID   : $($cfg.Ssid)"
        Write-Host "密码   : $($cfg.Passphrase)"
        Write-Host "状态   : $($tm.TetheringOperationalState)"

        $ip = $null
                for ($i = 0; $i -lt 10 -and -not $ip; $i++) {
                    $ip = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
                        Where-Object { $_.IPAddress -eq '192.168.137.1' } |
                        Select-Object -First 1
                    if (-not $ip) { Start-Sleep -Seconds 1 }
                }
                if ($ip) {
                    Write-Host "热点网关: $($ip.IPAddress)（固件用它作为音频服务器地址）"
                }
                else {
                    Write-Warning '热点网卡还没拿到 192.168.137.1，稍后重跑 -Action status 确认。'
                }
    }

    'off' {
        $res = Wait-Operation ($tm.StopTetheringAsync()) ([Windows.Networking.NetworkOperators.NetworkOperatorTetheringOperationResult])
        Write-Host "关闭结果: $($res.Status)"
        Write-Host "状态   : $($tm.TetheringOperationalState)"
    }
}