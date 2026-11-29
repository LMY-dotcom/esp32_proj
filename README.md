# esp32_proj

ESP32-S3（N16R8）实验工程：**连接 Wi-Fi 并用 MAX98357A 播放网络音乐**（实验任务 ①-1），板上 WS2812 呼吸灯指示状态。

开发环境：**VS Code + PlatformIO IDE 扩展**（不是 Arduino IDE）。

---

## 1. 功能

| # | 功能 | 说明 |
| - | ---- | ---- |
| 1 | 开机自检 | 打印芯片型号、Flash、PSRAM，一眼确认板型配置是否正确 |
| 2 | 板子自建热点 | 板子开 SoftAP（`esp32-audio`），PC 连上来当音频服务器，见第 3 节 |
| 3 | 网络音乐播放 | HTTP 下载 MP3 → MP3 解码 → I²S 输出到 MAX98357A 播放 |
| 4 | 播放列表 | 本地 HTTP 文件播完自动切下一首，列表循环；AP_MODE=0 时本地服务不可用才回退到公网 HTTP 直播流 |
| 5 | 本地优先 | 本地 HTTP 服务是**严格首选**：只要它可用就绝不播公网；回退期间每 30 s 回头探测，服务恢复即自动切回 |
| 6 | 服务器自动发现 | AP 模式下枚举已接入站点的 IP 并逐个试连 8000 端口，无需写死 PC 地址 |
| 7 | 网络预检 | 拉流前逐级打印 DNS → TCP →（TLS）耗时与结论，失败时能明确指出卡在哪一步 |
| 8 | 呼吸灯 | 板上 WS2812 约 3 s 周期呼吸，带 gamma 校正；颜色随状态变化 |
| 9 | 运行遥测 | 每 3 s 打印 `src/track/running/sr/bps/ch/vol/heap`，无示波器也能判断是否真在解码 |

### 1.1 呼吸灯状态色

| 颜色 | 含义 |
| ---- | ---- |
| 灭 | 启动中 |
| 蓝 | 正在连 Wi-Fi |
| 绿 | Wi-Fi 就绪，尚未开始播放 |
| 青 | 播放中 |
| 红 | 出错（PSRAM/I²S/网络失败） |

### 1.2 任务划分（重要）

呼吸灯与音频**必须分在两个 RTOS 任务里**：

- `ESP32-audioI2S` 的 `info()` 事件是**入队**的，实际派发在 `Audio::loop()` 内的 `get_info()`；
- 一旦 `connecttohost()` 在网络不通时阻塞，`loop()` 永不执行，串口日志和呼吸灯会一起停摆。

因此本工程：`ledTask`（独立呼吸）+ `audioTask`（预检/拉流/解码）+ `loop()`（仅遥测）。

---

## 2. 硬件

- 核心板：**YD-ESP32-S3-classics**（ESP32-S3-WROOM-1，**16 MB Flash + 8 MB Octal PSRAM**）
- 板载 USB 转串口：**沁恒 CH34x 系**（VID `0x1A86`，非 ESP32-S3 原生 USB）
- 板上 WS2812：数据脚默认 **GPIO48**
- 功放：**MAX98357A**（I²S 输入 + 3 W D 类功放），接 4 Ω/8 Ω 小喇叭
- 麦克风：INMP441（本任务不初始化，留给后续录音任务）

### 2.1 接线（与实验图 2 一致）

| ESP32-S3 | MAX98357A | 说明 |
| -------- | --------- | ---- |
| GPIO15 | **BCLK** | 位时钟 |
| GPIO16 | **LRC** | 左右声道时钟（WS） |
| GPIO7 | **DIN** | 串行数据 |
| 5V | **Vin** | 同时把 **SD** 脚短接到 Vin（选左声道，避免静音） |
| GND | **GND** | 同时把 **GAIN** 脚短接到 GND（15 dB 增益） |

喇叭接 MAX98357A 的 `+` / `-`（不要接 GND，它是桥接输出）。

> **INMP441（本任务不用）**：WS=GPIO4、SCK=GPIO5、SD=GPIO6。接线图里这部分保持不动即可。

> **GPIO48 与 GPIO38**：`variants/esp32s3` 的默认值是 48，本板原理图也命中 `IO48`，故默认用 48。
> 若烧录后**串口正常但灯不亮**，把 `platformio.ini` 里的 `-DPIN_RGB=38` 取消注释即可切换（部分 v1.1 版本用 38）。

### 2.2 为什么板子自己开热点（关键坑）

最初的设计是「板子连外部 Wi-Fi → 连 PC 上的 HTTP 服务」，实测三种组网全部失败，可按下面的证据链复现：

| 组网 | 现象 | 根因 |
| ---- | ---- | ---- |
| A. 板子连 PC 移动热点 | PC 端热点起不来 | 本机 Intel AX201 驱动无法启动 SoftAP（`netsh wlan show drivers` → `Hosted network: No`，事件日志 `Netwtw12` 5010，WinRT `StartTetheringAsync` 返回 `WiFiDeviceOff`） |
| B. 板子与 PC 同连 `nuaawifi-2.4g` | 板子出网正常（公网 TCP 7–18 ms），但访问 PC 的 8000 端口超时 | 校园网 AP 开了**客户端隔离**：pktmon 抓 TCP 8000 共 681 行，板子 IP 命中 **0 次**；ARP 表里 网关/PC/板子 三个 IP 共享同一 MAC（代理 ARP），PC ping 板子 100% 丢包 |
| C. 走公网音频源 | 拿到 3185 字节登录页 | `nuaawifi-2.4g` 是 **Portal 网页认证**（华为 ME60）。未认证时板子被 302 到 `http://211.65.106.6/a79.htm?wlanuserip=...`，即登录页而不是音频流；该校还拦截嵌入式 TLS 握手（TCP 443 通，握手 12 s 超时） |

**采用方案**：板子自己开 SoftAP（`esp32-audio` / `esp32audio`），PC 作为客户端连上来当音频服务器。

- AP 与它自己的客户端处于**同一个 BSS**，不受客户端隔离限制；
- 不依赖校园网认证，也不需要外网；
- 板子知道每个已接入站点的 IP（`esp_wifi_ap_get_sta_list_with_ip()`），逐个体试 8000 端口，
  连得通的就是音频服务器 —— PC 地址由 DHCP 分配、随时可能变，因此固件里不写死。

板子固定为 `192.168.4.1`，PC 连上后一般拿到 `192.168.4.2`。

> **代价**：PC 连到这 个热点时会断开校园网（同时失去外网）。本地 HTTP 服务跑在本机回环/热点网卡上，
> 断开外网不影响播放；只在需要重新下载示例曲目时才需要临时切回校园网。

若确实要换回「板子连外部 SSID」（比如用手机热点），编译时覆盖宏即可，无需改代码：

```ini
build_flags =
  -DAP_MODE=0
  -DWIFI_SSID='"esp32-link"'
  -DWIFI_PASS='"esp32test123"'
  -DLOCAL_AUDIO_HOST='"192.168.137.1"'
```

---

## 3. 运行方式（重要）

### 3.1 连接板子热点并启动本地 HTTP 音频服务

1. **烧录固件**（板子会自动开热点）：

   ```powershell
   scripts\flash-utf8.bat COM4
   ```

2. **让 PC 连接 Wi-Fi `esp32-audio`**，密码 `esp32audio`。

   > **不要用「任务栏点一下」或 `netsh wlan add profile`**：本机这两条路都不通，原因见下表。
   > 已验证可用的是 `scripts\wifi-connect.ps1`：
   >
   > ```powershell
   > powershell -NoProfile -ExecutionPolicy Bypass -File scripts\wifi-connect.ps1 `
   >   -Ssid esp32-audio -Password esp32audio
   > # 成功输出：[wifi] 已连接 IP=192.168.4.2（耗时 1s）
   > ```
   >
   > 断开板子热点、恢复原来的校园网自动连接：
   >
   > ```powershell
   > powershell -NoProfile -ExecutionPolicy Bypass -File scripts\wifi-connect.ps1 -Restore
   > ```
   >
   > 为什么不能直接点任务栏，或者用 `netsh wlan add profile`：
   >
   > | 试过的做法 | 结果 |
   > | ---------- | ---- |
   > | `netsh wlan add profile filename=...` | 对**任何**文件都报 `An attempt was made to load a program with an incorrect format.`（`ERROR_BAD_FORMAT`） |
   > | 原样重导入 `netsh wlan export profile` 的产物 | 能解析，只报「profile 已存在」 |
   > | 把导出文件改一个字符再导入 | 又回到 `ERROR_BAD_FORMAT` |
   > | 直接 P/Invoke `WlanSetProfile` | 恒返回 `0x53A`，连合法 XML 也失败 |
   >
   > 结论：`wlansvc` 的**配置文件写入路径**被安全软件（本机为 360）拦截，与位数、编码、XML 内容无关。
   > 脚本改走 **临时配置文件**（`wlan_connection_mode_temporary_profile`）：profile XML 只在内存里用一次、
   > 不落盘，完全绕开被拦截的写入路径，实测可连、可长时间保持。
   >
   > **自动重连抢占**：Windows 会周期性扫描并把连接抢回「自动连接」的已保存网络，
   > 表现为连上板子热点后 20~30 s 又掉回校园网。`wifi-connect.ps1` 生成的临时 profile 用
   > `<connectionMode>auto</connectionMode>`，实测可稳定保持 70 s 以上不再被抢。
   > 若仍被抢，加 `-Hold` 临时把其它配置改成手动（原状记在 `%TEMP%\esp32-wifi-auto-state.json`），
   > 用完执行 `-Restore` 复原。

3. **启动本地 HTTP 音频服务**（mp3 放在仓库 `audio/` 目录）：

   ```powershell
   # 默认监听 0.0.0.0:8000，服务 audio/ 目录
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\serve-audio.ps1
   ```

固件不写死 PC 地址：启动时和每次起播前都会枚举已接入站点的 IP，逐个试连 8000 端口，
串口会打印 `[ap] 探测 192.168.4.x:8000 -> OK`。`audio/*.mp3` 不入库（体积大），
脚本发现缺失会自动下载 3 首免版权示例曲目。换成自己的音乐时，把文件放进 `audio/`
并同步修改 `src/main.cpp` 里的 `kTrackPaths`。

> **关掉 Windows 防火墙对 8000 的拦截**。曾实测「规则已存在但仍然不通」，最后定位是客户端隔离
> 而非防火墙；换到 AP 方案后若仍不通，先确认这条入站规则：
>
> ```powershell
> New-NetFirewallRule -DisplayName "ESP32 audio 8000" -Direction Inbound -Protocol TCP `
>   -LocalPort 8000 -Action Allow -Profile Any
> ```
>
> 单独调试服务端（不经过 ps1 包装）：
>
> ```powershell
> python scripts\serve_audio.py --root audio --port 8000 --bind 0.0.0.0 --verbose
> curl.exe -I http://127.0.0.1:8000/song1.mp3          # 应看到 Accept-Ranges: bytes
> curl.exe -D - -o NUL -H "Range: bytes=0-1" http://127.0.0.1:8000/song1.mp3   # 应 206
> ```

服务实现是 [scripts/serve_audio.py](scripts/serve_audio.py)，没有直接用 `python -m http.server`，原因是：

| 问题 | `http.server` | 本工程 |
| ---- | ------------- | ------ |
| 并发 | 单线程，ESP32 占住连接时其它请求被阻塞 | `ThreadingHTTPServer`，多客户端并发 |
| 协议 | 默认 HTTP/1.0 + `Connection: close`，音频库会周期性重连并打 `slow stream` | HTTP/1.1 长连接 |
| 断点续传 | 不返回 `Accept-Ranges`，也不处理 `Range` | 返回 `Accept-Ranges: bytes`，支持 `bytes=a-b` / `bytes=a-` / `bytes=-N`（206 + `Content-Range`） |
| 缓存 | 无 `Last-Modified` 协商 | 支持 `If-Modified-Since` → 304 |

### 3.2 本地优先与回退

**本地 HTTP 服务是严格首选音源。** 判断顺序：

1. 正常状态：每首都先试本地播放列表；成功就播放，**绝不回退公网**。
2. 本地失败：记一次连续失败。`AP_MODE=1`（默认）时板子没有外网出口，直接交给上层每 5 s 重试，
   不浪费 30 s 去试公网流；`AP_MODE=0` 时本轮改试公网直播流，进入「回退状态」。
3. 回退状态：之后每 `kLocalRetryMs`（30 s）回头探测一次本地服务；
   - 播放中探测成功 → `stopSong()` 后立刻切回本地曲目（串口打 `检测到本地 HTTP 服务已就绪，切回本地`）；
   - 切歌时探测成功 → 直接播本地（串口打 `本地 HTTP 服务已恢复，切回本地音源`）。
4. 公网也失败 → 复位回退状态，下一轮重新走完整的「本地优先」判断。

`AP_MODE=0` 时回退目标是公网纯 HTTP 直播流（Icecast，80 端口，不涉及 TLS）：

- `http://icecast.omroep.nl/radio4-bb-mp3`（古典）
- `http://icecast.omroep.nl/radio2-bb-mp3`（流行）
- `http://icecast.omroep.nl/3fm-bb-mp3`（流行/摇滚）

直播流没有固定长度，且服务端常用 `Connection: close`，长时间播放会出现周期性
`slow stream` / `Stream lost -> reconnect`，这是正常现象，库会自动重连。

### 3.3 编译期可覆盖的宏

| 宏 | 默认值 | 说明 |
| -- | ------ | ---- |
| `AP_MODE` | `1` | `1`=板子开热点；`0`=板子连外部 SSID |
| `AP_SSID` / `AP_PASS` | `esp32-audio` / `esp32audio` | 热点名/密码（WPA2 密码至少 8 位） |
| `WIFI_SSID` / `WIFI_PASS` | `nuaawifi-2.4g` / 空 | 仅 `AP_MODE=0` 使用 |
| `LOCAL_AUDIO_HOST` | `192.168.4.2` | 仅作初值，运行时由自动发现覆盖 |
| `LOCAL_AUDIO_PORT` | `8000` | 本地 HTTP 服务端口 |
| `PIN_RGB` | `48` | 板载 WS2812 数据脚 |

---

## 4. 环境要求（重要）

| 组件 | 要求 | 本机实测 |
| ---- | ---- | -------- |
| VS Code | 任意较新版本 | ✔ |
| PlatformIO IDE 扩展 | `platformio.platformio-ide` | ✔ 3.3.4 |
| **PlatformIO Core** | **≥ 6.1.19** | ✔ **6.2.0.post1** |

无需安装任何额外的官方 SDK：Arduino-ESP32 3.3.11 及其底层组件由 PlatformIO 按需下载，
全部位于 `~/.platformio`（本机 `C:\Users\lt\.platformio`）内。

**为什么需要 Core ≥ 6.1.19**：本项目使用 pioarduino 平台（`55.03.311`），其 `platform.json` 声明
`engines.platformio = ">=6.1.19"`。Core 版本过低会直接报
`IncompatiblePlatform: ... depends on PlatformIO Core >=6.1.19` 并拒绝加载。

> **本机状态（已验证可编译）**：首次安装该平台时，其自带的依赖安装脚本会把
> Core 升级到 `pioarduino 6.2.0.post1`，从而满足要求 —— 当前 `pio --version` 输出即为
> `PlatformIO Core, version 6.2.0.post1`，`pio run` 已可正常完成完整构建。
> 若在别的机器上遇到 `IncompatiblePlatform`，把 Core 升级到 ≥ 6.1.19 即可：
> ```powershell
> & "C:\Users\lt\.platformio\penv\Scripts\python.exe" -m pip install -U platformio
> ```

**为什么不用官方 `espressif32` 平台**：官方平台锁定 Arduino-ESP32 **2.x**（`framework-arduinoespressif32 3.20017.0`），
而 `rgbLedWrite()` 是 Arduino-ESP32 **3.x** 才有的 API（2.x 只有已废弃的 `neopixelWrite()`）。
所以必须用 pioarduino（本项目锁定 `55.03.311` = Arduino-ESP32 **3.3.11**）。

> 六层开发环境结构、三者（VS Code / PlatformIO / pioarduino）的机制对比，以及本机版本实测与已知坑，
> 见 [docs/esp32-dev-env.md](docs/esp32-dev-env.md)。
> 本项目仅使用 **PlatformIO + pioarduino + Arduino-ESP32** 一条链路，不需要任何额外的官方 SDK 安装。

### 4.1 本机工具链复用（重要，请勿误删）

本机 GitHub 直连实测仅 **~140 KB/s**，而 pioarduino 需要下载：
`toolchain-xtensa-esp-elf` 压缩包约 **395 MiB** + `framework-arduinoespressif32-libs` 压缩包约 **285 MiB**
（解压后分别占用约 **1.36 GB** / **1.95 GB**，规划磁盘空间请按解压后体积算）。
为省掉其中 395 MiB 下载，本机把 Arduino IDE 已装的同版本编译器**目录联接（junction）**进了 PlatformIO：

| PlatformIO 包 | 类型 | 指向 |
| --- | --- | --- |
| `toolchain-xtensa-esp-elf` | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esp-x32\2601` |
| `framework-arduinoespressif32` | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\3.3.11` |
| `framework-arduinoespressif32-libs` | 真实目录 | 官方 `esp32-core-3.3.11-libs.tar.xz`（下载 285 MiB，解压后约 1.95 GB，含 `pioarduino-build.py`） |

之所以能复用：Arduino 侧 `esp-x32\2601` 的 GCC 为 `crosstool-NG esp-14.2.0_20260121`，
与 pioarduino `55.03.311` 要求的 `toolchain-xtensa-esp-elf 14.2.0+20260121` **完全一致**。

> **风险提示**：
> 1. 这两个 Junction 指向 **Arduino IDE 的安装目录**。若在 Arduino IDE 里卸载/升级 esp32 核心，
>    Junction 会失效，`pio run` 将报找不到编译器。届时删除 Junction 让 PlatformIO 重新下载即可：
>    ```powershell
>    Remove-Item "C:\.platformio\packages\toolchain-xtensa-esp-elf" -Force
>    Remove-Item "C:\.platformio\packages\framework-arduinoespressif32" -Force
>    pio run          # 会自动重新下载（约 395 MiB + 37 MiB，速度取决于网络）
>    ```
> 2. `framework-arduinoespressif32-libs` **不能**用 Arduino 的 `esp32s3-libs` 替代 ——
>    后者缺少 `esp32s3/pioarduino-build.py`（PlatformIO 专用胶水脚本），会在链接前报
>    `*** missing SConscript file ... pioarduino-build.py`。

### 4.2 其他机器 / 全新环境

若要在一台干净机器上复现，不必折腾上述 Junction，直接 `pio run` 让它完整下载即可，
只需注意：**首次安装 pioarduino 时 Python 依赖安装有 300 s 硬超时，大概率失败一次，重跑即可**。
若无障碍，一次 `pio run` 耗时约 45 分钟（取决于网速）。

---

## 5. 命令

### 5.1 本机推荐：用包装脚本

工程路径含中文（`C:\Users\李明月\Desktop\esp32_proj-main`），直接 `pio run` 会在链接阶段报
`ld.exe: cannot open map file ... Invalid argument`；而 PowerShell 直调 `pio.exe` 又会因进度条字符
`░`(U+2591) 触发 `UnicodeEncodeError: 'gbk'` 并假死。两个包装脚本已内置这两处规避
（`chcp 65001` + `PYTHONUTF8=1` + 把 `PLATFORMIO_BUILD_DIR` 指到纯 ASCII 目录）：

```powershell
# 编译（默认构建目录 C:\pio-build-esp32）
scripts\build-utf8.bat

# 编译 + 烧录（默认 COM4；端口不存在时 1 秒内失败退出，不会卡住）
scripts\flash-utf8.bat COM4

# 自定义构建目录（路径必须纯 ASCII）
scripts\build-utf8.bat D:\esp32-build
```

> `flash-utf8.bat` 会先检查端口是否存在。esptool 在端口不存在时不会立即报错，而是长时间重试
> （实测曾卡 53 分钟），因此这一步预检很关键。

### 5.2 通用命令

```powershell
# 编译
pio run

# 烧录（自动探测串口；也可 -p COMx 指定）
pio run -t upload

# 串口监视器（115200）
pio device monitor

# 一条命令：编译 + 烧录 + 监视
pio run -t upload -t monitor

# 清理
pio run -t clean
```

> `pio` 来自 PlatformIO Core 的 penv（本机为 `C:\.platformio\penv\Scripts\pio.exe`）。
> 若 `pio` 不在 PATH 中，直接用该全路径调用即可。
> Windows 上 `pio device monitor` 退出用 `Ctrl+]`。

---

## 6. 验收标准

| # | 判据 |
| - | ---- |
| C1 | `pio run` 成功，无 error（实测 Flash 31.5%、RAM 18.4%） |
| C2 | `pio run -t upload` 成功，串口出现 `Hash of data verified` |
| C3 | 自检行显示 `chip ESP32-S3 rev 2, flash 16 MB, psram 8 MB` |
| C4 | 板子热点就绪：`[ap] 就绪 IP=192.168.4.1 掩码=255.255.255.0`，PC 连上后出现 `[ap] 已连接客户端 1 个` |
| C5 | 服务器自动发现命中：`[ap] 探测 192.168.4.x:8000 -> OK` + `[src] 已选音频服务器 http://192.168.4.x:8000` |
| C6 | 串口出现解码器信息：`MPEG-1 Layer III`、`SampleRate (Hz)`、`Channels: 2`、`stream ready` |
| C7 | 每 3 s 的 `[stat]` 稳定显示 `running=1`，且 **喇叭实际出声** |
| C8 | 遥测行 `src=local`，说明音源来自 PC 本地 HTTP 服务 |
| C9 | 一首播完后 `本曲结束，切下一首`，自动播放列表中下一首 |
| C10 | WS2812 以约 3 s 周期平滑呼吸，颜色随状态变化（蓝→绿→青） |
| C11 | 连续运行 ≥ 5 min 无复位、无 `Guru Meditation` |
| C12 | 关掉本地服务再重开：串口先出现 `本地 HTTP 服务不可用（连续 N 首）` 与 `running=0`，服务恢复后 5 s 内出现 `[ap] 探测 ... -> OK` 并回到 `src=local running=1`（`AP_MODE=0` 时走 `src=fallback` 分支，30 s 内切回） |

---

## 7. 排错

| 现象 | 原因 / 处理 |
| ---- | ----------- |
| `IncompatiblePlatform: ... >=6.1.19` | PlatformIO Core 版本过低，升级 Core 到 ≥ 6.1.19（见第 4 节） |
| `Failed to install Python dependencies into penv` | pioarduino 安装 16 个 Python 依赖时有 **300 s 硬超时**（见 `platforms/espressif32/builder/penv_setup.py` 的 `timeout=300`）；网络慢就会失败。**再跑一次 `pio run` 即可**（依赖已缓存，第二次走缓存会很快通过） |
| `FileNotFoundError: ... 'esp-rom-elfs-*.tar.gz.tmp'` | 同类下载竞态，重跑即可 |
| `NetworkClientSecure has no member useBuiltinCACertBundle` | 音频库 4.x 走 `ESP_ARDUINO_VERSION_MAJOR >= 4` 分支，需在 `build_flags` 里加 `-DuseBuiltinCACertBundle=setInsecure` |
| `ld.exe: cannot open map file ... Invalid argument` | 工程路径含中文，把 `PLATFORMIO_BUILD_DIR` 指到纯 ASCII 目录；或直接用 `scripts\build-utf8.bat` |
| `UnicodeEncodeError: 'gbk' codec` 且 `pio` 假死 | PowerShell 直调 `pio.exe` 时进度条字符 `░` 触发 GBK 编码异常；改用 `.bat` 包装并设 `chcp 65001` + `PYTHONUTF8=1`（`scripts\build-utf8.bat` 已内置） |
| 烧录时长时间无输出、最后报 `Could not open COMx` | 端口不存在或板子已从 USB 掉线，esptool 会长时间重试（实测卡 53 分钟）。用 `scripts\flash-utf8.bat`，端口缺失时 1 秒退出；先确认 `GetPortNames()` 里有该端口 |
| 串口有输出、灯不亮 | WS2812 可能接 GPIO38，取消 `-DPIN_RGB=38` 注释后重新编译 |
| 呼吸灯与串口日志一起卡住 | `connecttohost()` 阻塞在 `setup()` 里导致 `Audio::loop()` 不执行；必须把音频放进独立任务（见 1.2 节） |
| `[audio] next URL: .../a79.htm?wlanuserip=...` | 板子连了校园 Portal 网络，拿到的是登录页；改用默认的 `AP_MODE=1` 板子自建热点（见 2.2 节） |
| `[net] TLS 失败（12000 ms）` | 校园网拦截嵌入式 TLS 握手；换纯 HTTP 源（80 端口） |
| `[net] TCP 失败 ... Host is unreachable` | 热点刚连上时 DNS/路由未就绪，等几秒会自动重试 |
| `[audio] slow stream` / `Stream lost -> reconnect` | 直播流无固定长度且服务端 `Connection: close`，库会自动重连；用本地文件源可避免 |
| 遥测行 `running=1` 但到处都连不上 8000 | 板子没连上 PC 的 8000 端口。先 `curl.exe -I http://127.0.0.1:8000/song1.mp3` 确认服务在；再确认 PC 的 Wi-Fi 已切到 `esp32-audio`；最后查防火墙入站 8000。服务恢复后 5 s 内会自动重新发现 |
| 日志反复出现 `本地 HTTP 服务不可用（连续 N 首）` 且 N 一直涨 | 服务端确实没起或端口不一致；用 `--verbose` 单独跑 `serve_audio.py` 看是否有请求进来 |
| `[ap] 尚无客户端连接` 一直刷 | PC 还没连上热点 `esp32-audio`，或连的是校园网。切到板子热点即可 |
| 连上 `esp32-audio` 后 20~30 s 又被拉回校园网 | Windows 周期性扫描并抢占「自动连接」的已保存网络。用 `scripts\wifi-connect.ps1`（临时 profile 为 `connectionMode=auto`，实测可稳定保持）；仍被抢时加 `-Hold`，用完 `-Restore` |
| `netsh wlan add profile` 报 `An attempt was made to load a program with an incorrect format.` | `wlansvc` 的配置文件写入路径被安全软件拦截（本机为 360），与编码/位数无关；改用 `scripts\wifi-connect.ps1` 的临时配置文件 |
| 启动 `scripts\*.ps1` 报 `Unexpected token` / `The string is missing the terminator` | PowerShell 5.1 按 GBK 读取无 BOM 的脚本，中文注释被打乱。保存时必须带 UTF-8 BOM（本仓库脚本已带） |
| 本地服务 `curl` 通但板子连不上 | 防火墙拦入站 8000；或 PC 没连到板子热点导致不在 `192.168.4.0/24`。先看串口有没有 `[ap] 已连接客户端 1 个` |
| 串口无任何输出 | 确认用的是**板上 USB 转串口**那个 USB-C 口；确认监视器波特率 115200；先关闭其它占用该 COM 口的程序 |
| 上传失败 `Could not open COM4, the port is busy` | 串口监视器占用同一端口，先关掉再烧录 |
| 上传握手失败 | 把 `upload_speed` 从 921600 降到 460800 或 115200 |
| PSRAM 显示 0 | 板型配置不对；确认 `board = esp32-s3-devkitc1-n16r8` |

---

## 8. 目录

```
esp32_proj/
├─ platformio.ini          # 板卡、平台、串口、构建参数、lib_deps
├─ src/main.cpp            # 全部逻辑（自检 + Wi-Fi + 网络预检 + 音频播放 + 呼吸灯）
├─ audio/                  # 本地 HTTP 音频服务提供出去的 mp3（song1~3）
├─ scripts/
│  ├─ hotspot.ps1          # 备用：开启/查询/关闭 PC 移动热点（仅 AP_MODE=0 且用热点出口时需要）
│  ├─ serve-audio.ps1      # 启动本地 HTTP 音频服务（板子首选音频源）
│  ├─ serve_audio.py       # 上述服务实现：多线程 + HTTP/1.1 + Range/Accept-Ranges
│  ├─ wifi-connect.ps1     # 连接板子热点（走 wlanapi 临时配置文件，绕开被拦截的 netsh 写入）
│  ├─ wait-flash.ps1       # 等串口出现 -> 自动烧录 -> 抓串口日志
│  ├─ build-utf8.bat       # 编译（绕开中文路径 + GBK 编码问题）
│  └─ flash-utf8.bat       # 编译 + 烧录（带端口预检）
├─ README.md               # 本文件
├─ .gitignore
└─ docs/
   ├─ agents.md            # 三个 agent 的协作说明
   ├─ esp32-dev-env.md     # 开发环境六层结构 + 工具链说明（合并文档，含矛盾更正）
   └─ assets/
      └─ dev-env-layers.png  # esp32-dev-env.md 引用的层次结构图
```

后续若要加录音功能（INMP441，GPIO4/5/6），注意 I²S 与播放共用外设，需分时复用或改用双 I²S 通道。
