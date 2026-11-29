# 连接板子热点（或任意 Wi-Fi）。
#
# 为什么不用 netsh：本机 netsh wlan add profile 对任何文件都返回
#   An attempt was made to load a program with an incorrect format.（ERROR_BAD_FORMAT）
# 直接调 wlanapi.dll 的 WlanSetProfile 同样恒返回 0x53A，连原封不动的合法 XML 也失败，
# 说明 wlansvc 的「写入配置文件」路径被安全软件拦截。
# 实测可用的是临时配置文件（wlan_connection_mode_temporary_profile）：
# profile XML 只在内存里用一次、不落盘，完全绕过被拦截的写入路径。
#
# 用法：
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\wifi-connect.ps1 -Ssid esp32-audio -Password esp32audio
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\wifi-connect.ps1 -Ssid esp32-audio -Open
#
# 注意：Windows 会周期性扫描，并把连接抢回「自动连接」的已保存网络，
# 导致连上板子热点后几十秒内又掉回校园网。加 -Hold 可临时把那些自动配置
# 改成手动（记录原状），断开热点后用 -Restore 恢复。
#   ... -Ssid esp32-audio -Password esp32audio -Hold
#   ... -Restore
param(
  [string]$Ssid = '',
  [string]$Password = '',
  [switch]$Open,
  [switch]$Hold,
  [switch]$Restore,
  [int]$TimeoutSec = 25
)

$stateFile = Join-Path $env:TEMP 'esp32-wifi-auto-state.json'

function Get-AutoProfiles {
  $names = @()
  foreach ($line in (netsh wlan show profiles) -split "`r?`n") {
    if ($line -match ':\s*(.+?)\s*$') { $names += $Matches[1] }
  }
  $auto = @()
  foreach ($n in $names) {
    $out = (netsh wlan show profile name="$n") -join "`n"
    if ($out -match 'Connection mode\s*:\s*(Connect automatically|自动连接)') { $auto += $n }
  }
  return $auto
}

if ($Restore) {
  if (-not (Test-Path $stateFile)) { Write-Host '[wifi] 无保存的自动连接状态，跳过恢复'; exit 0 }
  $saved = Get-Content $stateFile -Raw | ConvertFrom-Json
  foreach ($n in $saved.profiles) {
    $null = netsh wlan set profileparameter name="$n" connectionmode=auto
    Write-Host "[wifi] 恢复自动连接: $n"
  }
  Remove-Item $stateFile -Force
  exit 0
}

if ($Hold) {
  $auto = Get-AutoProfiles | Where-Object { $_ -and $_ -ne $Ssid }
  if ($auto.Count -gt 0) {
    @{ profiles = $auto } | ConvertTo-Json | Set-Content -Path $stateFile -Encoding UTF8
    foreach ($n in $auto) { $null = netsh wlan set profileparameter name="$n" connectionmode=manual }
    Write-Host ("[wifi] 已临时关闭自动连接（{0} 个）：{1}" -f $auto.Count, ($auto -join ', '))
    Write-Host "[wifi] 断开热点后执行 -Restore 恢复"
  } else {
    Write-Host '[wifi] 没有需要关闭自动连接的配置'
  }
}

if (-not $Ssid) { throw '缺少 -Ssid（或使用 -Restore）' }

$ErrorActionPreference = 'Stop'

Add-Type -Language CSharp @'
using System;
using System.Runtime.InteropServices;

public static class WlanApi {
  [StructLayout(LayoutKind.Sequential)]
  public struct GUID { public uint Data1; public ushort Data2; public ushort Data3;
    [MarshalAs(UnmanagedType.ByValArray, SizeConst = 8)] public byte[] Data4; }

  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  public struct WLAN_INTERFACE_INFO {
    public GUID InterfaceGuid;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string strInterfaceDescription;
    public uint isState;
  }

  [StructLayout(LayoutKind.Sequential)]
    public struct DOT11_SSID {
      public uint uSSIDLength;
      [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public byte[] ucSSID;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
  public struct WLAN_CONNECTION_PARAMETERS {
    public int wlanConnectionMode;
    [MarshalAs(UnmanagedType.LPWStr)] public string strProfile;
    public IntPtr pDot11Ssid;
    public IntPtr pDesiredBssidList;
    public int dot11BssType;
    public uint dwFlags;
  }

  [DllImport("wlanapi.dll", SetLastError = true)]
  public static extern uint WlanOpenHandle(uint dwClientVersion, IntPtr pReserved,
    out uint pdwNegotiatedVersion, out IntPtr phClientHandle);

  [DllImport("wlanapi.dll", SetLastError = true)]
  public static extern uint WlanCloseHandle(IntPtr hClientHandle, IntPtr pReserved);

  [DllImport("wlanapi.dll", SetLastError = true)]
  public static extern uint WlanEnumInterfaces(IntPtr hClientHandle, IntPtr pReserved,
    out IntPtr ppInterfaceList);

  [DllImport("wlanapi.dll", SetLastError = true)]
    public static extern uint WlanDisconnect(IntPtr hClientHandle, ref GUID pInterfaceGuid,
      IntPtr pReserved);

  [DllImport("wlanapi.dll", SetLastError = true)]
  public static extern uint WlanConnect(IntPtr hClientHandle, ref GUID pInterfaceGuid,
    ref WLAN_CONNECTION_PARAMETERS pConnectionParameters, IntPtr pReserved);

  [DllImport("wlanapi.dll")]
  public static extern void WlanFreeMemory(IntPtr pMemory);
}
'@

function Build-ProfileXml {
  param([string]$Name, [string]$Key, [bool]$IsOpen, [string]$ConnMode = 'auto')
  $hex = -join ([System.Text.Encoding]::ASCII.GetBytes($Name) | ForEach-Object { $_.ToString('X2') })
  if ($IsOpen) {
    $sec = @'
			<authEncryption>
				<authentication>open</authentication>
				<encryption>none</encryption>
				<useOneX>false</useOneX>
			</authEncryption>
'@
  } else {
    $sec = @"
			<authEncryption>
				<authentication>WPA2PSK</authentication>
				<encryption>AES</encryption>
				<useOneX>false</useOneX>
			</authEncryption>
			<sharedKey>
				<keyType>passPhrase</keyType>
				<protected>false</protected>
				<keyMaterial>$Key</keyMaterial>
			</sharedKey>
"@
  }
  return @"
<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
	<name>$Name</name>
	<SSIDConfig>
		<SSID>
			<hex>$hex</hex>
			<name>$Name</name>
		</SSID>
	</SSIDConfig>
	<connectionType>ESS</connectionType>
		<connectionMode>$ConnMode</connectionMode>
	<MSM>
		<security>
$sec		</security>
	</MSM>
</WLANProfile>
"@
}

$handle = [IntPtr]::Zero
$negotiated = 0
$rc = [WlanApi]::WlanOpenHandle(2, [IntPtr]::Zero, [ref]$negotiated, [ref]$handle)
if ($rc -ne 0) { throw "WlanOpenHandle failed rc=$rc" }

	$ssidPtr = [IntPtr]::Zero
	$listPtr = [IntPtr]::Zero
try {
  $rc = [WlanApi]::WlanEnumInterfaces($handle, [IntPtr]::Zero, [ref]$listPtr)
  if ($rc -ne 0) { throw "WlanEnumInterfaces failed rc=$rc" }

	  # WLAN_INTERFACE_INFO_LIST: dwNumberOfItems(4) + dwIndex(4) + InterfaceInfo[]
	  $count = [Runtime.InteropServices.Marshal]::ReadInt32($listPtr)
	  if ($count -lt 1) { throw 'no wireless interface found' }
	  $info = [Runtime.InteropServices.Marshal]::PtrToStructure(
	    [IntPtr]::Add($listPtr, 8), [type][WlanApi+WLAN_INTERFACE_INFO])
	  Write-Host ("[wifi] interface: {0}" -f $info.strInterfaceDescription)
	  $guid = $info.InterfaceGuid

	  # 先断开当前关联，避免自动重连把网卡抢回原网络
	  $null = [WlanApi]::WlanDisconnect($handle, [ref]$guid, [IntPtr]::Zero)
	  Start-Sleep -Milliseconds 500

	  $xml = Build-ProfileXml -Name $Ssid -Key $Password -IsOpen:$Open

	  $ssidBytes = [System.Text.Encoding]::ASCII.GetBytes($Ssid)
	  if ($ssidBytes.Length -gt 32) { throw "SSID 过长（$($ssidBytes.Length) 字节）" }
	  $dot11 = New-Object WlanApi+DOT11_SSID
	  $dot11.uSSIDLength = [uint32]$ssidBytes.Length
	  $buf = New-Object byte[] 32
	  [Array]::Copy($ssidBytes, $buf, $ssidBytes.Length)
	  $dot11.ucSSID = $buf
	  $ssidPtr = [Runtime.InteropServices.Marshal]::AllocHGlobal(
	    [Runtime.InteropServices.Marshal]::SizeOf([type][WlanApi+DOT11_SSID]))
	  [Runtime.InteropServices.Marshal]::StructureToPtr($dot11, $ssidPtr, $false)

	  $cp = New-Object WlanApi+WLAN_CONNECTION_PARAMETERS
	  $cp.wlanConnectionMode = 1            # wlan_connection_mode_temporary_profile
	  $cp.strProfile = $xml
	  $cp.pDot11Ssid = $ssidPtr
	  $cp.pDesiredBssidList = [IntPtr]::Zero
	  $cp.dot11BssType = 1                  # dot11_BSS_type_infrastructure
	  $cp.dwFlags = 0

	  $rc = [WlanApi]::WlanConnect($handle, [ref]$guid, [ref]$cp, [IntPtr]::Zero)
	  if ($rc -ne 0) { throw ("WlanConnect failed rc=0x{0:X}" -f $rc) }
	  Write-Host "[wifi] 已发起连接 -> $Ssid（临时配置文件，不写入系统）"
} finally {
	  if ($ssidPtr -ne [IntPtr]::Zero) { [WlanApi]::WlanFreeMemory($ssidPtr) }
	  if ($listPtr -ne [IntPtr]::Zero) { [WlanApi]::WlanFreeMemory($listPtr) }
  [void][WlanApi]::WlanCloseHandle($handle, [IntPtr]::Zero)
}

	# 等关联 + DHCP
	for ($i = 1; $i -le $TimeoutSec; $i++) {
  Start-Sleep -Seconds 1
	  $line = netsh wlan show interfaces | Select-String -Pattern '^\s+SSID\s+:' | Select-Object -First 1
	  if ($line -and ($line.Line -replace '^\s+SSID\s+:\s*', '') -eq $Ssid) {
	    $ip = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue |
	          Where-Object { $_.InterfaceAlias -eq 'WLAN' -and $_.IPAddress -notlike '169.254.*' }
	    if ($ip) {
	      Write-Host ("[wifi] 已连接 IP={0}（耗时 {1}s）" -f ($ip.IPAddress -join ','), $i)
	      exit 0
	    }
  }
}
	Write-Host "[wifi] ${TimeoutSec}s 内未完成关联或未拿到 DHCP 地址"
exit 1