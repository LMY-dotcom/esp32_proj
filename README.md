# esp32_proj

ESP32-S3（N16R8）最小验板工程：**串口输出 `hello nuaa...` + 板上 WS2812 呼吸灯**。

开发环境：**VS Code + PlatformIO IDE 扩展**（不是 Arduino IDE）。

---

## 1. 功能

| # | 功能 | 说明 |
| - | ---- | ---- |
| 1 | 串口问候 | 开机打印 `hello nuaa...`，之后每 2 s 重复一次（心跳） |
| 2 | 开机自检 | 打印芯片型号、Flash、PSRAM、堆内存，用于一眼确认板型配置是否正确 |
| 3 | 呼吸灯 | 板上 WS2812 以约 3 s 周期平滑「渐亮 → 渐灭」，带 gamma 校正 |

全程用 `millis()` 做非阻塞调度，后续可直接在同一 `loop()` 里追加 WiFi / 音频任务。

---

## 2. 硬件

- 核心板：**YD-ESP32-S3-classics**（ESP32-S3-WROOM-1，**16 MB Flash + 8 MB Octal PSRAM**）
- 板载 USB 转串口：**沁恒 CH34x 系**（VID `0x1A86`，非 ESP32-S3 原生 USB）
- 板上 WS2812：数据脚默认 **GPIO48**

> **GPIO48 与 GPIO38**：`variants/esp32s3` 的默认值是 48，本板原理图也命中 `IO48`，故默认用 48。
> 若烧录后**串口正常但灯不亮**，把 `platformio.ini` 里的 `-DPIN_RGB=38` 取消注释即可切换（部分 v1.1 版本用 38）。

---

## 3. 环境要求（重要）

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

### 3.1 本机工具链复用（重要，请勿误删）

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
>    Remove-Item "C:\Users\lt\.platformio\packages\toolchain-xtensa-esp-elf" -Force
>    Remove-Item "C:\Users\lt\.platformio\packages\framework-arduinoespressif32" -Force
>    pio run          # 会自动重新下载（约 395 MiB + 37 MiB，速度取决于网络）
>    ```
> 2. `framework-arduinoespressif32-libs` **不能**用 Arduino 的 `esp32s3-libs` 替代 ——
>    后者缺少 `esp32s3/pioarduino-build.py`（PlatformIO 专用胶水脚本），会在链接前报
>    `*** missing SConscript file ... pioarduino-build.py`。

### 3.2 其他机器 / 全新环境

若要在一台干净机器上复现，不必折腾上述 Junction，直接 `pio run` 让它完整下载即可，
只需注意：**首次安装 pioarduino 时 Python 依赖安装有 300 s 硬超时，大概率失败一次，重跑即可**。
若无障碍，一次 `pio run` 耗时约 45 分钟（取决于网速）。

---

## 4. 命令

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

> `pio` 来自 PlatformIO Core 的 penv（本机为 `C:\Users\lt\.platformio\penv\Scripts\pio.exe`）。
> 若 `pio` 不在 PATH 中，直接用该全路径调用即可。

---

## 5. 验收标准

| # | 判据 |
| - | ---- |
| C1 | `pio run` 成功，无 error |
| C2 | `pio run -t upload` 成功，板子自动复位 |
| C3 | 115200 串口出现 `hello nuaa...`，之后每 2 s 重复 |
| C4 | 自检行显示 `flash 16 MB (expect 16)`、`psram 8 MB (expect 8)` |
| C5 | WS2812 以约 3 s 周期平滑亮灭，无闪烁、无跳变 |
| C6 | 连续运行 ≥ 5 min 无复位、无 `Guru Meditation` |

---

## 6. 排错

| 现象 | 原因 / 处理 |
| ---- | ----------- |
| `IncompatiblePlatform: ... >=6.1.19` | PlatformIO Core 版本过低，升级 Core 到 ≥ 6.1.19（见第 3 节） |
| `Failed to install Python dependencies into penv` | pioarduino 安装 16 个 Python 依赖时有 **300 s 硬超时**（见 `platforms/espressif32/builder/penv_setup.py` 的 `timeout=300`）；网络慢就会失败。**再跑一次 `pio run` 即可**（依赖已缓存，第二次走缓存会很快通过） |
| `FileNotFoundError: ... 'esp-rom-elfs-*.tar.gz.tmp'` | 同类下载竞态，重跑即可 |
| 串口有输出、灯不亮 | WS2812 可能接 GPIO38，取消 `-DPIN_RGB=38` 注释后重新编译 |
| 串口无任何输出 | 确认用的是**板上 USB 转串口**那个 USB-C 口；确认监视器波特率 115200；先关闭其它占用该 COM 口的程序 |
| 上传失败 “端口被占用” | 先关掉 PlatformIO/Arduino 的串口监视器再上传 |
| 上传握手失败 | 把 `upload_speed` 从 921600 降到 460800 或 115200 |
| PSRAM 显示 0 | 板型配置不对；确认 `board = esp32-s3-devkitc1-n16r8` |

---

## 7. 目录

```
esp32_proj/
├─ platformio.ini          # 板卡、平台、串口、构建参数
├─ src/main.cpp            # 全部逻辑（问候 + 自检 + 呼吸灯）
├─ README.md               # 本文件
├─ .gitignore
└─ docs/
   ├─ agents.md            # 三个 agent 的协作说明
   ├─ esp32-dev-env.md     # 开发环境六层结构 + 工具链说明（合并文档，含矛盾更正）
   └─ assets/
      └─ dev-env-layers.png  # esp32-dev-env.md 引用的层次结构图
```

后续要做 MP3 / 网络播放，建议在 `lib_deps` 里加 `ESP32-audioI2S`，并把播放任务放进同一个 `loop()`；
注意 I2S 引脚不要与 WS2812（GPIO48）冲突。
