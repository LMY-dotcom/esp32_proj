# ESP32-S3 开发环境与工具链说明

> 本仓库（`esp32_proj`）的开发环境选型、层次结构与问题排查参考。
> 采用 **VS Code + PlatformIO + pioarduino + Arduino-ESP32** 单一技术路线，不依赖任何额外安装的官方 SDK。

## 1. 范围与术语约定

- **SDK / 框架**：提供 API、驱动与运行时库的代码集合。
- **平台（platform）**：PlatformIO 中描述某个芯片家族的包，**声明**所需的编译工具链、烧录工具与框架；
  对应的二进制由 PlatformIO 下载到 `~/.platformio/packages`，并非随平台包一起下发。
- **路径记法**：本文用 `~` 表示用户主目录；Windows 下对应 `%USERPROFILE%`（PowerShell 中也可用 `$HOME`）。
- **构建系统**：决定「如何编译与链接」的工具与脚本（本项目为 PlatformIO 的 SCons 构建）。
- 本文描述机制与关系；本机实测版本见第 7 节，且会随发布节奏变化。

---

## 2. 开发环境架构与构建链路

### 2.1 环境层次结构

<img src="./assets/dev-env-layers.png" alt="ESP32-S3 开发环境层次结构图" width="540">

ESP32-S3 开发环境 · 从上到下：

| 层                          | 组件                                        | 版本                                     | 作用                                     |
| --------------------------- | ------------------------------------------- | ---------------------------------------- | ---------------------------------------- |
| 第 1 层：开发工具（IDE）    | **VS Code**                                 | `1.145.1`                                | 编辑代码、查看项目、调试操作             |
| 第 2 层：开发插件           | **PlatformIO IDE**                          | `3.3.4`                                  | 提供编译、烧录和串口监视界面             |
| 第 3 层：构建管理核心       | **PlatformIO Core**                         | `6.2.0.post1`（要求 ≥ 6.1.19）           | 依赖管理和构建调度                       |
| 第 4 层：芯片开发平台       | **pioarduino**                              | `55.03.311`                              | 对接 ESP32 芯片及 Arduino 3.x 生态       |
| 第 5 层：编译依赖与运行框架 | **Arduino-ESP32 + Xtensa GCC + ESP32 libs** | `3.3.11` / `14.2.0` / `3.3.11`（见下注） | Arduino API、交叉编译器、底层库/构建脚本 |
| 第 6 层：硬件运行目标       | **ESP32-S3（N16R8）**                       | —                                        | 16 MB Flash + 8 MB PSRAM                 |

> **第 5 层版本口径**：`3.3.11` 是 Arduino-ESP32 Core 的版本（图中标注的 `ESP32 libs 3.3.11` 指
> `esp32-core-3.3.11-libs.tar.xz` 这个**来源包**）。该包在 PlatformIO 中的实际包版本是
> `5.5.5+sha.b774170ff46`（按内含底层版本编号），详见第 8.4 节。
> GCC 完整版本为 `14.2.0+20260121`（crosstool-NG `esp-14.2.0_20260121`）。

相邻两层之间的衔接关系：

```text
第 1 层  VS Code
   ↓ 通过扩展集成开发能力
第 2 层  PlatformIO IDE 3.3.4
   ↓ 调用底层构建引擎
第 3 层  PlatformIO Core 6.2.0.post1（≥ 6.1.19）
   ↓ 加载指定的开发平台
第 4 层  pioarduino 55.03.311
   ↓ 协调框架、编译器与底层库
第 5 层  Arduino-ESP32 3.3.11 ┃ Xtensa GCC 14.2.0 ┃ ESP32 libs 3.3.11
   ↓ 编译、链接生成固件并烧录
第 6 层  ESP32-S3（N16R8）：16 MB Flash + 8 MB PSRAM
```

### 2.2 组件定位

| 名称           | 一句话定位                                                                                        | 提供方          |
| -------------- | ------------------------------------------------------------------------------------------------- | --------------- |
| **VS Code**    | 通用代码编辑器，本身**不含**任何 ESP32 能力，靠扩展补齐                                           | Microsoft       |
| **PlatformIO** | 跨芯片的嵌入式开发平台，负责项目管理、编译、烧录、依赖管理                                        | PlatformIO Labs |
| **pioarduino** | PlatformIO 生态中**面向 ESP32 Arduino 的社区分支**：既有平台包分支，也有 IDE 扩展分支和 Core 分支 | pioarduino 社区 |

一句话区分：VS Code 是「壳」；PlatformIO 是「负责把内容编译烧录进去的施工队 + 包管理器」；
pioarduino 是这支施工队里**更激进跟进新版 Arduino-ESP32** 的一支，且它把三层（扩展 / Core / 平台）都做过分支。

#### 2.2.1 VS Code

- **定义**：基于 Electron 的跨平台源代码编辑器。
- **作用**：
  - 作为宿主，承载 `PlatformIO IDE` 扩展或 `pioarduino IDE` 扩展；
  - 通过 C/C++ 扩展提供 IntelliSense、跳转、调试界面；
  - 内置终端可直接运行 `pio` 命令。
- **不做的事**：不管理工具链、不解析 `platformio.ini`、不烧录设备。卸载扩展后，VS Code 对 ESP32 一无所知。
- **相关文件**：`extensions.json`、`settings.json`、`c_cpp_properties.json`（本项目由 PlatformIO 自动生成，已列入 `.gitignore`）、`launch.json`。

#### 2.2.2 PlatformIO

- **定义**：开源跨平台嵌入式开发**平台与生态**，包含：
  - CLI 核心 `pio`；
  - 平台包（`espressif32`、`ststm32`、`atmelsam` 等）；
  - 框架包（本项目使用 Arduino）；
  - 库注册表（Registry）与依赖解析；
  - IDE 集成（VS Code 的 PlatformIO IDE 扩展等）。
- **作用**：
  - **声明式项目配置**：`platformio.ini` 描述板卡、框架、依赖、构建参数与串口；
  - **自动获取工具链**：按 `platform` 拉取 GCC、esptool、框架源码到 `~/.platformio`；
  - **依赖管理**：`lib_deps` + `pio pkg install`，支持注册表、Git、本地路径；
  - **统一命令**：`pio run`、`pio run -t upload`、`pio device monitor`、`pio run -t clean`；
  - **多环境构建**：一个 ini 内多个 `[env:*]`，快速切换板卡 / 框架 / 参数。

#### 2.2.3 pioarduino

- **定义**：社区维护的 ESP32 分支生态。它**在三层上各有产物**，且三者版本号彼此独立：

  | 层       | 产物                                                        | 本机状态                                                                                |
  | -------- | ----------------------------------------------------------- | --------------------------------------------------------------------------------------- |
  | 平台包   | `platform-espressif32` 的社区分支（`55.03.x`）              | 项目正在使用 `55.03.311`                                                                |
  | IDE 扩展 | `pioarduino.pioarduino-ide`（PlatformIO IDE 的社区分支）    | 本项目列为不推荐；本机实际使用官方 `platformio.platformio-ide 3.3.4`                    |
  | Core     | `pioarduino` / `pioarduino-core`（fork 版 PlatformIO Core） | 由平台安装脚本装入 penv（`6.2.0.post1`）                                                 |

- **作用**：作为 PlatformIO 链路中的**可替换平台**，提供更新的 Arduino-ESP32 组合与新芯片支持；
  安装平台时，其 `builder/penv_setup.py` 会向 penv 额外安装一份 fork 版 Core，以满足新平台对 Core 版本的更高要求。
- **使用方式**：在 `platformio.ini` 中把 `platform` 指向 pioarduino 的发行地址（本项目锁定 zip 直链），其余命令与官方平台一致。
- **代价**：非官方维护、版本节奏快，与官方注册表库的兼容性需自行验证；CI 可复现性依赖锁定具体版本。

#### 2.2.4 组件对照

| 维度           | VS Code                | PlatformIO               | pioarduino                          |
| -------------- | ---------------------- | ------------------------ | ----------------------------------- |
| 层次           | 编辑器 / 宿主          | 平台与生态（编排层）     | 平台分支 + Core 分支 + IDE 分支     |
| 是否自带工具链 | 否                     | 间接（自动下载并调用）   | 同 PlatformIO（依赖平台包内工具链） |
| 配置文件       | 扩展设置、`tasks.json` | `platformio.ini`         | `platformio.ini`                    |
| 命令入口       | 命令面板 / 任务        | `pio`                    | `pio`                               |
| 依赖来源       | —                      | PlatformIO Registry      | 同 PlatformIO                       |
| 能否独立使用   | 可，但无 ESP32 能力    | 可（CLI 独立于 VS Code） | 需配合 PlatformIO Core / IDE        |

---

### 2.3 构建链路

#### 2.3.1 本项目采用的唯一路线

```text
VS Code
  └─ PlatformIO IDE 扩展（或 pioarduino IDE 扩展）
       └─ 平台包（pioarduino，本项目锁定 55.03.311）
            └─ 框架（Arduino-ESP32 3.3.11）
                 └─ pio 调用 Xtensa GCC / esptool
                      └─ 设备
```

配置：`platformio.ini`　命令：`pio run` / `pio run -t upload` / `pio device monitor`

> 本机**只保留这一条链路**，不存在第二套构建入口，因此也不会出现「两套产物目录互相打架、
> 改了配置没生效」的问题。

#### 2.3.2 PlatformIO 平台选择

```mermaid
flowchart TD
    VSCode[VS Code<br/>代码编辑器] --> PIOIDE[PlatformIO IDE 扩展<br/>项目管理 / 编译 / 烧录 / 串口监视]
    PIOIDE --> Official[官方 espressif32 平台<br/>PlatformIO 官方维护]
    PIOIDE --> Pioarduino[pioarduino 平台<br/>社区维护的分支]
    Official --> FW[Arduino-ESP32 框架]
    Pioarduino --> FW
```

**文本版流程**（与上图内容一致）：

```text
[VS Code]
    │
    ▼
[PlatformIO IDE 扩展]  项目管理 / 编译 / 烧录 / 串口监视
    │
    ├─ 官方 espressif32 平台   （PlatformIO 官方维护）
    └─ pioarduino 平台         （社区维护的分支）
    │
    ▼
[Arduino-ESP32 框架]
```

即 pioarduino 是「同一条 PlatformIO 链路里的可选平台」，与官方平台**互斥但可切换**：
单个 `env` 只能指定一个 `platform`，需要对比时可用不同 `[env:*]`。

#### 2.3.3 官方 `espressif32` 与 pioarduino

| 对比              | 官方 espressif32     | pioarduino                                   |
| ----------------- | -------------------- | -------------------------------------------- |
| 定位              | 官方 ESP32 开发平台  | 社区维护的 ESP32 平台分支                    |
| VS Code 扩展      | PlatformIO IDE       | 可用 PlatformIO IDE，也可用 `pioarduino IDE` |
| Arduino 框架      | 支持                 | 支持                                         |
| Arduino-ESP32 3.x | 本机 6.12.0 仍是 2.x | 重点关注 / 优先支持                          |
| 新款 ESP32 芯片   | 取决于平台更新节奏   | 通常跟进更快                                 |
| 配置方式          | `platformio.ini`     | `platformio.ini`                             |
| 维护方与稳定性    | 官方，更新节奏保守   | 社区，节奏快，兼容性需自行验证               |

> **时效性提醒**：上表描述的是**相对状态**，会随官方 `espressif32` 平台发版而变化，引用前请核对当前发布说明。

---

## 3. 命令速查

| 任务           | 命令                                                     |
| -------------- | -------------------------------------------------------- |
| 选择芯片       | 在 `platformio.ini` 写 `board = esp32-s3-devkitc1-n16r8` |
| 配置项         | 编辑 `platformio.ini` / `build_flags`                    |
| 编译           | `pio run`                                                |
| 烧录           | `pio run -t upload`                                      |
| 串口监视       | `pio device monitor`                                     |
| 编译+烧录+监视 | `pio run -t upload -t monitor`                           |
| 清理           | `pio run -t clean`                                       |
| 安装依赖       | `pio pkg install` / 在 `lib_deps` 声明                   |
| 查看版本       | `pio --version`                                          |
| 产物目录       | `.pio/build/<env>/`                                      |

---

## 4. 选型建议

1. **只要 Arduino 生态、快速原型** → PlatformIO + `framework = arduino`（本项目）。
2. **需要 Arduino-ESP32 3.x 或较新的 ESP32 芯片** → 用 pioarduino 平台（本项目正是这种情况）。
3. **教学 / 多芯片课程** → PlatformIO 的多 `[env:*]` 优势明显，一次配置可切换板卡与框架。
4. **保持单一构建入口** → 不要在同一工程引入第二套构建系统，避免两套产物目录与「改了配置没生效」的假象。

**本项目为什么必须用 pioarduino**：官方 `espressif32 6.12.0` 的 `framework-arduinoespressif32 = ~3.20017.0`，
即 **Arduino-ESP32 2.x**；而本项目使用的 `rgbLedWrite()` 是 3.x 新增 API（2.x 仅有已废弃的 `neopixelWrite()`），
因此必须改用 pioarduino 平台（`55.03.311` = Arduino-ESP32 3.3.11）。

---

## 5. 常见误区

1. 「pioarduino 是一个新的 IDE / 扩展」——**它确实提供**一个 VS Code 扩展（`pioarduino.pioarduino-ide`，PlatformIO IDE 的社区分支），
   但本项目当前真正安装并使用的是官方 `platformio.platformio-ide 3.3.4`；pioarduino 的**主要产物仍是平台包**。
2. 「Arduino-ESP32 是纯裸机库」——Arduino-ESP32 Core 3.x 内部构建在一份预编译的底层组件之上，
   该底层随 `framework-arduinoespressif32-libs` 一起提供，**不需要单独安装**，也没有独立的命令行工具。
3. 「`pio --version` 显示的就是 pip 里的 `platformio` 包版本」——penv 里可能同时存在多个都提供 `platformio` 模块的发行版，
   最终哪份生效取决于最后安装的那一份（本机现状见第 7.2 节）。

---

## 6. 常见问题处置（针对本项目）

| 现象                                                 | 原因 / 处理                                                                                                  |
| ---------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| `IncompatiblePlatform: ... >=6.1.19`                 | PlatformIO Core 版本低于平台 `engines` 要求。升级 Core，或让 pioarduino 的安装脚本把 penv 升到 `6.2.0.post1` |
| `Failed to install Python dependencies into penv`    | `builder/penv_setup.py` 中 Python 依赖安装有 **`timeout=300`** 硬超时；网络慢会失败，重跑一次（走缓存）即可  |
| `FileNotFoundError: ... 'esp-rom-elfs-*.tar.gz.tmp'` | 下载竞态，重跑即可                                                                                           |
| 串口有输出、灯不亮                                   | WS2812 可能接 GPIO38，取消 `platformio.ini` 里 `-DPIN_RGB=38` 的注释后重新编译                               |
| 串口无任何输出                                       | 确认用的是**板上 USB 转串口**那个 USB-C 口；确认监视器波特率 115200；先关闭其它占用该 COM 口的程序           |
| 上传「端口被占用」                                   | 先关掉串口监视器再上传                                                                                       |
| 上传握手失败                                         | 把 `upload_speed` 从 921600 降到 460800 或 115200                                                            |
| PSRAM 显示 0                                         | 板型配置不对；确认 `board = esp32-s3-devkitc1-n16r8`                                                         |

---

## 7. 本机核实结果（2026-11-06 复核）

### 7.1 实测版本

下表为 2026-11-06 的核实结果。「项目使用」列说明工程配置或要求；
「官方对照」列中的包版本是官方 `espressif32 6.12.0` 的声明，不代表本项目使用的版本。
`—` 表示不适用或未核实。

| 项 | 官方对照 | 项目使用 | 本机实测 |
| -- | -------- | -------- | -------- |
| VS Code | — | VS Code | `1.145.1` |
| VS Code 扩展 | PlatformIO IDE | 推荐官方 PlatformIO IDE | `platformio.platformio-ide 3.3.4`；`ms-vscode.cpptools 1.35.6` |
| PlatformIO Core | 平台要求 `^6` | 平台要求 `>=6.1.19` | `6.2.0.post1` |
| 芯片平台 | `espressif32 6.12.0` | 锁定 pioarduino `55.03.311` | `55.03.311` |
| Arduino Core | `~3.20017.0`（Arduino-ESP32 2.x） | Arduino，由平台提供 | `3.3.11` |
| Arduino libs | — | 由平台提供 | `5.5.5+sha.b774170ff46` |
| Xtensa GCC | `toolchain-xtensa-esp-elf 14.2.0+20241119`（可选包） | 由平台提供 | `14.2.0+20260121` |
| 调试器 GDB | `~12.1.0`（可选包） | 由平台提供 | `17.1.0+20260402` |
| 烧录工具 esptool | `~2.40900.0` | 由平台提供 | `5.3.0` |
| ROM ELF | — | 由平台提供 | `2024.10.11` |

项目使用 Arduino 框架和 `rgbLedWrite()`；官方平台对照仅供参考。本次 `pio run` 编译成功，
RAM 使用 6.9%、Flash 使用 4.8%，产物为 `.pio/build/esp32_proj/firmware.elf`。
项目平台和框架配置见 `platformio.ini`；版本可用 `pio --version` 和 `pio pkg list` 查看。

扩展推荐见 `.vscode/extensions.json`：项目推荐官方 PlatformIO IDE；社区版 `pioarduino.pioarduino-ide`
和 `Jason2866.esp-decoder` 当前未安装；`ms-vscode.cpptools-extension-pack 1.5.1` 虽列为不推荐，仍安装在本机。

### 7.2 penv 中的 Core 发行版

当前 `~/.platformio/penv` 中有 `pioarduino 6.2.0.post1` 和 `platformio 6.2.0` 两个发行版；
未发现旧记录中的 `pioarduino-core 6.1.19` 或 `platformio 6.1.18`。
`pio --version` 与 `platformio.__version__` 均报告 `6.2.0.post1`；`pip list` 显示的是发行版元数据版本，二者口径不同。

### 7.3 pioarduino 兼容矩阵（`platform.json` 逐条核对）

| pioarduino 平台 | `engines.platformio` | Arduino-ESP32 |
| --------------- | -------------------- | ------------- |
| `55.03.312-1`   | `>=6.2.0`            | 3.3.12        |
| `55.03.311`     | `>=6.1.19`           | 3.3.11        |
| `55.03.37`      | `>=6.1.18`           | 3.3.7         |
| `55.03.32`      | `>=6.1.18`           | 3.3.2         |
| `55.03.31`      | `>=6.1.18`           | 3.3.1         |
| `54.03.20`      | `>=6.1.16`           | 3.2.0         |
| `53.03.13`      | `>=6.1.16`           | 3.1.3         |

`pio pkg list -g --only-platforms` 当前还列出 `55.03.312-1`、`55.03.37` 和官方 `6.12.0`；
输出会将版本规范化显示为 `55.3.312`、`55.3.37`。项目实际仍使用 `55.03.311`。

### 7.4 工具链复用（junction）与体积

本机复用了 Arduino IDE 安装目录中的同版本工具，以减少下载：

| PlatformIO 包                       | 类型         | 目标或来源                                                      |
| ----------------------------------- | ------------ | --------------------------------------------------------------- |
| `toolchain-xtensa-esp-elf`          | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esp-x32\2601`    |
| `framework-arduinoespressif32`      | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\3.3.11` |
| `framework-arduinoespressif32-libs` | 真实目录     | `esp32-core-3.3.11-libs.tar.xz`（含 `pioarduino-build.py`）     |

工具链版本与 pioarduino 要求一致。工具链下载约 **395 MiB**、解压后约 **1356 MB**；
libs 下载约 **285 MiB**、解压后约 **1951 MB**。

> **注意**：升级或卸载 Arduino IDE 中的 ESP32 核心可能使这两个 Junction 失效，需要让 PlatformIO 重新下载。
> libs 包不能直接替换为 Arduino 的 `esp32s3-libs`，后者缺少 `pioarduino-build.py`。

---

## 8. 历史记录：合并前的 5 处冲突（已判定）

原 `dev-env-layers.md` 与 `esp32-toolchain.md` 已合并入本文并删除；合并时发现 5 处相互冲突或与实测不符之处，
下表保留判定结论，避免后续重复踩坑。

### 8.1 冲突 1：PlatformIO Core 到底是 6.1.18 还是 6.2.0.post1

**旧说法**：一份文档写 `6.1.18`（并称因它导致 `IncompatiblePlatform`），另一份写 `6.2.0.post1`。

**实测**：`pio --version` → `PlatformIO Core, version 6.2.0.post1`；`site-packages/platformio` 的最后写入时间为
2026-11-02 00:49，属于 `pioarduino-6.2.0.post1`。

**判定**：**`6.2.0.post1` 正确**。`6.1.18` 描述的是「pioarduino 首次安装完成之前」的状态，
该问题已被 pioarduino 的 `penv_setup.py` 通过「再装一份 fork 版 Core」自动解决，属于**已过期的历史现象**。

### 8.2 冲突 2：pioarduino 有没有独立 VS Code 扩展

**旧说法**：pioarduino「通常**不是**替代 PlatformIO IDE 的独立 VS Code 扩展」，且标注该项「未查证」。

**实测**：Marketplace 上确实存在扩展 **`pioarduino.pioarduino-ide`**（PlatformIO IDE 的社区 fork，约 6.4 万次安装，
仓储 `pioarduino/pioarduino-vscode-ide`，Apache-2.0）。它与 `platformio.platformio-ide` 是**两个可互相替代的扩展**。

**判定**：旧说法**错误或过时**——扩展确实存在。但**本机并未启用它**：实际生效的是官方 `platformio.platformio-ide 3.3.4`。
即 **「存在」与「在用」是两件事**。若后续切换到 `pioarduino.pioarduino-ide`，
需注意它**不再自动安装 C/C++ IntelliSense 扩展**，要手动装 `ms-vscode.cpptools` 或 `clangd`。

### 8.3 冲突 3：pioarduino 是否只是「平台包分支」

**旧说法**：「是*平台包*的分支，**不是** `platformio-core` 的分支」。

**实测**：`pip list` 显示 penv 中装有 `pioarduino 6.2.0.post1` 与 `pioarduino-core 6.1.19`，
二者的 Summary 均为 "pioarduino core is needed to run pioarduino Platform espressif32"，
且 `RECORD` 中**都包含顶层 `platformio` 包**——即它们就是 PlatformIO Core 的 fork，安装时会覆盖 `site-packages/platformio`。

**判定**：旧说法**只对一半**。准确表述是：pioarduino 的**主产品**是平台包分支，
但在安装该平台时，其 `builder/penv_setup.py` 会向 penv 装入 **fork 版 Core**，
这也是它能满足 `engines.platformio >= 6.2.0` 之类新要求的手段。

### 8.4 冲突 4：第 5 层「ESP32 libs 的版本号」

**旧说法**：ESP32 libs **3.3.11**。

**实测**：`pio pkg list` → `framework-arduinoespressif32-libs @ 5.5.5+sha.b774170ff46`；
它的 `.piopm` 里 `uri` 才指向 `esp32-core-3.3.11-libs.tar.xz`。

**判定**：`3.3.11` 是**来源包（Arduino Core 版本）**的名字，不是该 PlatformIO 包的版本号。
图中标注作为「来源标识」可接受，但**不能当成包版本**用于排查。同理，第 5 层的 `Xtensa GCC 14.2.0` 完整版本是 `14.2.0+20260121`。

### 8.5 冲突 5：396 MB / 285 MB 的口径

**旧说法**：`toolchain-xtensa-esp-elf` 为 **396 MB**，`framework-arduinoespressif32-libs` 为 **285 MB**。

**实测**：这两个数是**压缩包下载体积**（395 MiB / 285 MiB）；解压后占用分别为 **1356 MB** / **1951 MB**，
相差 3.4 倍和 6.8 倍。

**判定**：数值本身正确，但**口径未写明**。规划磁盘空间时应按解压后体积计算（见第 7.4 节）。

### 8.6 已核对无误的结论

| 结论                                                                   | 核对结果                                                 |
| ---------------------------------------------------------------------- | -------------------------------------------------------- |
| 官方 `espressif32 6.12.0` 只带 Arduino-ESP32 2.x（`~3.20017.0`）       | ✅                                                        |
| pioarduino `55.03.311` = Arduino-ESP32 3.3.11，`engines >=6.1.19`      | ✅                                                        |
| 7.3 兼容矩阵全部 7 行                                                  | ✅ 逐条核对 `platform.json` 无误                          |
| Arduino 侧 `esp-x32\2601` GCC = `crosstool-NG esp-14.2.0_20260121`     | ✅ 与 pioarduino 要求一致，Junction 可复用                |
| `framework-arduinoespressif32-libs` 不能换成 Arduino 的 `esp32s3-libs` | ✅ 本机核对：`pioarduino-build.py` 仅存在于 PlatformIO 侧 |
| `builder/penv_setup.py` 存在 `timeout=300` 的依赖安装调用              | ✅ 第 401/423/454/509 行                                  |

---

## 9. 未确认事项

1. 官方 `espressif32` 后续版本何时内置 Arduino-ESP32 3.x；需查对应发行说明。
2. `pioarduino.pioarduino-ide` 与官方 `platformio.platformio-ide` 能否在同一 VS Code 实例中共存而不抢占命令；
   若切换需评估（见第 8.2 节）。
3. penv 中 `pioarduino` 与 `platformio` 的发行版元数据版本不同，后续升级是否会改变 `pio --version` 的结果尚未验证；
   升级后若出现 `IncompatiblePlatform`，按第 6 节第 1 行处理。
