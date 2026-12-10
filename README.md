# platform-ac79

面向珠海杰理 **AC791N (WL82, PI32v2 `r3`)** 的开源 FreeRTOS 底座、标准 `ArduinoCore-API` 兼容层与 PlatformIO 工程，已在小度 PCB 上实机跑通 **小智 AI 全双工实时语音对话（含硬件 `AUX3` 回声消除 AEC 与离线唤醒词 KWS）**、**Wi-Fi / TLS 1.2 / WebSocket** 与 **BLE**。

- 详细硬件底座、实机校准参数、坑点备忘与工程交接记录见 [`HANDOVER.md`](./HANDOVER.md)。
- **首次刷机 / 初始 24 KiB USB CDC Bootloader 刷入教程**见 [`docs/uboot_flash_guide.md`](./docs/uboot_flash_guide.md)（内含 `bootloader/` 镜像与免驱动 Mask ROM 刷写脚本）。
- 本仓库仅包含自主编写与开源协议允许分发的代码；官方 SDK 头文件与最小化射频/基带二进制库（`third_party/`）被 `.gitignore` 排除，不入库 Git。

## 核心特性（均已在小度 PCB 实机验证）

- **原生 LLVM 23 `pi32v2` 工具链支持**：原生 PlatformIO SCons 管线 + 上游 `jvitkauskas/pi32v2-llvm` Release 自动下载（支持 macOS / Linux / Windows、C++14、`.init_array` 与 `ld.lld`）。
- **全双工小智 AI 语音助手（`src/XiaozhiClient.*`）**：
  - 完整兼容 `xiaozhi-esp32` WebSocket v1 协议（HTTPS OTA + WSS `hello`/JSON/Opus 二进制帧）。
  - 支持 **`realtime`（默认全双工实时打断）** / **`auto`（半双工 + AEC 辅助 KWS 唤醒打断）** / **`manual`（按键对讲）** 三种监听模式即时切换。
  - 基于定点 `libopus` 1.4（16 kHz 上传 / 24 kHz CELT SWB 流式播放）与 512 ms SDRAM SPSC 环形缓冲。
- **硬件 `AUX3` 回声消除（`lib/ac79-aec`）**：
  - 利用片上 `MIC1 + AUX3` 同步双通道采集 DAC 功放前参考信号，纯 32 位定点 NLMS（零 `__divdi3` 软件 64 位除法）+ 220 Hz 二阶 Butterworth HPF（`AecHpf220`）+ 双讲检测（DTD），实测稳态回声抑制（ERLE）达 **30–38 dB**，双讲语音保留清晰。
- **离线自定义唤醒词（`lib/ac79-kws`）**：
  - 轻量级 MFCC + DTW 离线唤醒引擎，支持串口/按键录制自定义唤醒词模板并持久化到 `LittleFS`，可在待机态离线触发语音会话。
- **标准 ArduinoCore-API 与无线协议栈**：
  - 网络：`WiFi`（STA/SoftAP/Scan/RSSI/自动重连）、`lwIP`、`WiFiClientSecure`（上游 Apache-2.0 `mbedTLS v2.28.9` + 硬件 `JL_RAND` 熵源）、`HTTPClient`、`WebServer`、`SNTP`、`WebSocketClient`、`WiFiManager`。
  - 蓝牙：`BLE`（基于 `btctrler.a` 的低功耗蓝牙桥接与广播/GATT 基础能力）。
  - 存储与外设：`.ram_code` 安全 NOR Flash 驱动、`Preferences`（双扇区 CRC32 NVS）、`LittleFS`、硬件 `1 µs` `micros()`、安全 GPIO 保护、`analogRead` / `analogWrite` / `attachInterrupt`、`Wire`、`SPI`、`HardwareSerial`、USB CDC `Serial`（1200 bps 免按键刷机）。

## 目录结构

| 目录 | 说明 |
| :--- | :--- |
| `os/` | MIT FreeRTOS 内核、`os/port/pi32v2/` 移植层与 `os/osal/` 适配层 |
| `board/` | 启动汇编、Bank 2 XIP 链接脚本、`audio_codec.c`（DAC + MIC1/AUX3 双通道 ADC）、`norflash_nvs.c`（`.ram_code`）、`usb_cdc.c`、板级安全引脚与按键 |
| `net/` | `lwIP`、`mbedTLS v2.28.9`、`wifi_glue.c`、`wifi_crypto.c`、`dhcps.c` |
| `bt/` | 蓝牙控制器胶水层（`bt_glue.c`、`bt_lbuf.c`） |
| `audio/` | 上游 BSD-3-Clause 定点 `libopus 1.4` 及移植配置 |
| `fs/` | 上游 BSD-3-Clause `LittleFS` |
| `core/` | 标准 `ArduinoCore-API` C++14 核心、外设驱动、`Audio`/`Mic`/`BLE`/`WiFi`/`Preferences`/`LittleFS` |
| `lib/` | PlatformIO 组件库：`ac79-aec`、`ac79-kws`、`ac79-opus`、`ac79-websocket`、`ac79-wifimanager` |
| `bootloader/` | 初始 24 KiB USB CDC Bootloader (`boot24k_new.bin`)、`PC0` 拉高 (`pc0_high.bin`) 与实验性 SPI0 RPC Stub (`pc0_spi_stub.bin`, WIP) |
| `platform/ac79/` | PlatformIO 本地平台定义、板级 Variant（`pins_arduino.h`）与构建/烧录脚本 |
| `tools/` | SDK 最小抽取、符号审计、`elf2bin.py`、`pack_app.py`、`cdc_flash.py`、`open_spi_rpc/` |
| `src/` | `XiaozhiClient` 语音状态机、`llvm23_hw_verify` 硬件/copex 自检、`main.cpp` |

## 依赖准备与合规说明

1. **PlatformIO Core（必装，底座构建与依赖管理入口）**：
   - 安装 [PlatformIO Core (`pio`)](https://platformio.org/install/cli)（或 VS Code PlatformIO IDE 插件）。工程通过 `platformio.ini` 中的 `platform = symlink://platform/ac79` 加载本地 AC79 平台，并自动拉取 `lib_deps`（如 `ArduinoJson@^7`）。
   - **跨平台提示**：默认环境 `xiaodu_pcb` 使用 PlatformIO 原生 SCons `env.BuildProgram()` 管线（macOS / Linux / Windows 均可直接 `pio run` 编译并输出至 `.pio/build/xiaodu_pcb/`，同时提供 `tools/build.py` 供脱离 PlatformIO 单独构建）；Linux 刷机需将当前用户加入 `dialout` 组（或配置 `VID=0x4C4A` 的 `udev` 规则）；Windows 未开启开发者模式时可将 `platformio.ini` 中的 `symlink://platform/ac79` 改为 `file://platform/ac79`。
2. **交叉编译工具链（自动下载）**：
   - 首次运行 `pio run` 或 `python3 tools/build.py` 时，由 `tools/toolchain.py` 自动按系统架构下载并缓存上游预编译包 `jvitkauskas/pi32v2-llvm`（`pi32v2-23.1.7-2`，支持 `macos-arm64` / `macos-x64` / `linux-x64` / `linux-arm64` / `windows-x64`）；离线环境可通过环境变量 `LLVM23_DIR` 或 `platformio.ini` 的 `custom_llvm23_dir` 指向已解压的同构 Release 目录。
3. **第三方 SDK 最小抽取（不入库，上游协议 Apache-2.0）**：
   - 本项目基于杰理官方 [`fw-AC79_AIoT_SDK`](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK) 的 `release/AC79NN_SDK_V1.2.0` 分支（实测对应 commit：`0617f4cc09685332aaf1104893718291c54ee5bb`）。拉取并执行抽取脚本即可生成 `third_party/ac79_min/`：
     ```sh
     mkdir -p third_party
     git clone -b release/AC79NN_SDK_V1.2.0 https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git third_party/fw-AC79_AIoT_SDK
     git -C third_party/fw-AC79_AIoT_SDK checkout 0617f4cc09685332aaf1104893718291c54ee5bb
     python3 tools/extract_sdk.py
     ```
   - 抽取脚本仅保留实际参与链接的 5 个射频/蓝牙基带库（`wl_wifi.a`、`wl_rf_common.a`、`wpasupplicant.a`、`hsm.a`、`btctrler.a`）、`newlib`（`include/` + `libc.a`/`libm.a`）及上游 `LICENSE`（共 114 个文件 / 15.5 MiB），抽取完成后可删除 `third_party/fw-AC79_AIoT_SDK` 释放空间；严禁链接 `cpu.a`、`lwip_2_2_0.a`、`libmbedtls_3_4_0.a`。
4. **Wi-Fi 凭据**：
   - 严禁将 Wi-Fi SSID/密码写入任何受 Git 追踪的文件；可通过环境变量 `PLATFORMIO_BUILD_FLAGS` / `EXTRA_CFLAGS` 注入，或通过串口命令写入本地 NVS。

## 构建、烧录与仿真

### PlatformIO 构建与一键烧录（推荐主流程）

默认环境为 `xiaodu_pcb`（输出至 `.pio/build/xiaodu_pcb/app_bank2.bin`）：

```sh
export PLATFORMIO_BUILD_FLAGS='-DWIFI_TEST_SSID=\"YourSSID\" -DWIFI_TEST_PWD=\"YourPassword\"'
pio run
pio run -t upload
pio device monitor
pio run -t emu
```

### 直接调用纯 Python 构建脚本（脱离 PlatformIO 调试用）

> 首次脱离 `pio run` 单独编译前，请先执行一次 `pio run` 拉取 `ArduinoJson` 依赖至 `.pio/libdeps/`。

```sh
python3 tools/build.py --pack
python3 tools/build.py --flash
```

## 8 MiB SPI NOR Flash 安全分区

刷机工具与打包脚本强制保护 Bootloader 与原厂 Bank 1，仅将自制固件写入 Bank 2，可随时擦除 `0x346000` 起始 1 个扇区切回原厂固件：

| 偏移范围 | 大小 | 用途 | 规则 |
| :--- | :--- | :--- | :--- |
| `0x000000 .. 0x006000` | 24 KiB | USB CDC Bootloader + `isd_config.ini` | 只读保护，严禁修改 |
| `0x006000 .. 0x346000` | ~3.25 MiB | Bank 1 原厂固件（救生艇） | 保持不动 |
| `0x346000 .. 0x780000` | ~4.22 MiB | Bank 2 自制固件区 | `pio run -t upload` 刷写区 |
| `0x780000 .. 0x7F0000` | 448 KiB | `LittleFS` 文件系统（含 KWS 唤醒词模板） | `.ram_code` 安全擦写 |
| `0x7F0000 .. 0x7FE000` | 56 KiB | `Preferences` (NVS) 双扇区持久化 | `.ram_code` 安全擦写 |
| `0x7FE000 .. 0x800000` | 8 KiB | 尾部保留区 / `key_mac` | 只读保留，严禁擦写 |

## Wi-Fi 网页配网流程

固件内置 `WiFiManager`、DHCP 服务端（`net/lwip_port/dhcps.c`）与本地引导 DNS（UDP `53` 端口），支持免编译网页配网并将凭据持久化至 NVS（`Preferences` 命名空间 `wifi_cfg`）：

1. **自动联网优先**：设备上电后优先读取 NVS 中已保存的 Wi-Fi 凭据自动连接；未保存凭据时，若编译期通过 `PLATFORMIO_BUILD_FLAGS` 传入了默认测试凭据，则回退使用该凭据。
2. **启动配网热点**：通过 USB CDC 串口发送 `c` 进入配网模式（超时 `180 s`），设备扫描周边热点后开启无密码热点 `AC79-Xiaodu-Setup`。
3. **打开配网页面**：手机或电脑连接 `AC79-Xiaodu-Setup` 后由内置 DHCP 自动分配地址并引导打开配网页；若未自动弹出，手动在浏览器访问 `192.168.1.1`。
4. **保存并联网**：在页面选择扫描到的 Wi-Fi（或手动输入 SSID）并填写密码，点击 `Save & Connect`。凭据写入 NVS 后，设备自动关闭热点切回 STA 模式连接路由器，随后自动完成 SNTP 校时并接入小智 WebSocket，后续掉电重启自动重连。
5. **首次绑定小智激活码**：新设备首次联网向小智后台请求 OTA 时，在 USB CDC 串口监视器（115200 bps，`pio device monitor`）会打印 `[XZ] ACTIVATION REQUIRED! code=<6位激活码> msg=...`；待激活期间随时按实体键 `K11` 或串口发送 `s` 也会在 `[STATUS] ... act=<6位激活码>` 尾部显示。在小智控制台输入激活码完成绑定后，固件会自动轮询 OTA（或串口发送 `w` 立即重试）并连上 WebSocket。

## 常用交互控制

- **实体按键**：`K6` 通话/停止/打断、`K9` 循环音量、`K6+K9` 切换监听模式（`realtime` / `auto` / `manual`）、`K11` 打印运行状态。
- **USB CDC 串口命令（115200 bps）**：`k` 触发对话、`a` 打断播报、`m` 切换监听模式、`v` 调节音量、`u` 录制离线唤醒词、`x` 清空唤醒词、`p` 开关 KWS 调试日志、`c` 启动 SoftAP 配网、`w` 重连小智、`e` 运行 AEC 回路测试、`r` 麦克风回环、`o` Opus 自检、`f` LittleFS 自检、`n` SNTP 校时、`l` BLE 广播与扫描、`d` 音频寄存器诊断、`s` 打印系统状态、`b` 软复位进 Bootloader。

## 后续待办路线（Roadmap / TODO）

1. **小智整机体验完善**
   - [x] 唯一设备 MAC：按 `factory_flash` → NOR `flash_uid` → `NVS` 三层派生唯一本地管理单播 MAC，支持个人账号独立绑定小智后台。
   - [x] 设备端 MCP 语音控制：接入小智 MCP JSON-RPC 2.0 工具调用，支持语音调节音量、查询电量、切换监听模式与查询设备状态。
   - [x] 状态反馈与掉电记忆：音量档位与监听模式经 1.5 s 防抖持久化至 NVS，并补全联网/音量/模式/低电量提示音反馈（小度 PCB 无板载 LED）。
2. **免编译配网与外设收尾**
   - [x] SoftAP + DHCP（`WiFiManager` + `net/lwip_port/dhcps.c`）实机端到端网页配网验收。
   - [ ] `HardwareSerial`（`Serial1` / `Serial2`）WL82 `IOMAP` 管脚复用与 RX 中断队列（代码已实现并编译通过，待 USB-TTL / 回环实机验收）。
3. **算力与功耗优化**
   - [ ] `KwsFrontend` 接入 `copex` 硬件定点对数加速（`ac79_fix_ln_q24`）。
   - [ ] 为 `lib/ac79-aec` 与 `audio/opus` 单独启用 `-O2` 编译以进一步降低实时语音 CPU 占用。
4. **模拟器与工程化**
   - [ ] `xiaodu` 模拟器补齐 `0xe1cc` 等指令解码、SFR `0x0001000c` 建模与无头回归脚本。
   - [x] `platform/ac79/builder/main.py` 进阶为原生 PlatformIO SCons LDF 并接入上游 Release 工具链自动下载。

## 开源协议与致谢

- 本项目原创代码采用 [MIT License](./LICENSE)。
- 集成的上游开源组件保留各自原协议：FreeRTOS（MIT）、lwIP（BSD-3-Clause）、mbedTLS（Apache-2.0）、libopus（BSD-3-Clause）、LittleFS（BSD-3-Clause）、ArduinoJson（MIT）。
