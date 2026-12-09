# AC791N (WL82) 项目交接文档（LLVM 23 + 全双工小智 + 硬件 AEC + 离线 KWS 实机通过）

本文档汇总截至 **LLVM 23 原生工具链切主、BLE/copex 硬件验证、离线唤醒词 KWS、硬件 `AUX3` 回声消除 AEC 与全双工 `realtime` 小智语音通话实机验收通过** 的全部状态、硬件与 Flash 安全边界、仓库结构、构建烧录命令、已知坑点、模拟器优化项及下一步待办路线。

---

## 1. 项目目标、当前进度与红线约束

- **目标芯片与硬件**：小度 PCB（珠海杰理 **AC791N / WL82**，双核 32-bit **PI32v2 `r3`**，320 MHz 主频，2 MiB 合封 SDRAM，8 MiB SPI NOR Flash）。
- **核心目标**：构建干净、可复用的 **开源 FreeRTOS + 标准 `ArduinoCore-API` C++14 + PlatformIO + LLVM 23 原生 `pi32v2`** 底座，并完整落地 **小智 AI 全双工语音助手**（含硬件回声消除与离线唤醒）。
- **当前里程碑（均已实机验收）**：
  - **Phase 1–4 & 阶段 A–D**：开源 FreeRTOS + OSAL、Bank 2 XIP、DCDC/电源/音频/按键/USB CDC（1200 bps 免按键刷机）、标准 `ArduinoCore-API`、上游 Apache-2.0 `mbedTLS v2.28.9`、定点 `libopus 1.4`、`.ram_code` 安全 `LittleFS` + `Preferences`、`WebServer`、`SNTP`、`WiFiManager`、`ArduinoJson@7`。
  - **LLVM 23 原生 `pi32v2` 切主**：默认环境切至 `xiaodu_pcb_llvm23`（`LLVM23=1`，原生 `clang` + `ld.lld`，`.init_array` 构造表，零 Docker 编译），并通过 `src/llvm23_hw_verify.cpp` 验证 `copex` 硬件数学扩展指令（当前 `app.elf` 含 182 条 `copex` 指令，主要位于自检与音调生成）。
  - **BLE 基础栈打通**：新增 `bt/`（`bt_glue.c`、`bt_lbuf.c`）与 `core/BLE.*`，链接白名单 `btctrler.a` 跑通低功耗蓝牙基础链路。
  - **硬件 `AUX3` 回路 AEC（`lib/ac79-aec`）**：打通 `MIC1 + AUX3` 同步双通道 DMA 采集（`Mic.beginWithRef(16000U)`），导出可复用的 Q14 DF2T 220 Hz 二阶 Butterworth HPF（`AecHpf220`），NLMS 权重更新全 32 位定点化（`llvm-objdump -r` 确认已彻底消除 `__divdi3` 软件 64 位除法）；实测单讲稳态 ERLE 达 **30–38.5 dB**，双讲 DTD 触发稳定且人声保留清晰。
  - **离线自定义唤醒词（`lib/ac79-kws`）**：MFCC + DTW 离线唤醒引擎，模板持久化于 `LittleFS`，`run_kws_enroll()` 已统一使用 `AecHpf220` 与 120 ms 提示音；`core/Audio.*` 增加 `muted_` 追踪与 `130 ms` PA4 功放解静音建立延时，解决短提示音被 Class-D 功放抗爆音斜坡吞没的问题。
  - **全双工 `realtime` 小智语音通话（`src/XiaozhiClient.*`）**：默认进入 `XZ_MODE_REALTIME`（可经 `K6+K9` 或串口 `m` 在 `realtime` / `auto` / `manual` 间循环切换）；60 ms Opus 编码拆为 3×20 ms AEC 块，Opus 复杂度设为 `1`、`xz_mic` 优先级 `8`、`rx_queue_` 预缓冲 `6` 帧，消除 TTS 播放卡顿（`underruns` 清零）；支持 `XZ_SPEAKING` 期间收到非空 `stt` 立即全双工打断（`auto` 模式下支持 AEC 辅助 KWS 唤醒打断）；音量档位 `{4096, 8192, 12288, 16384}`（默认 `12288`）。

### 安全与开源合规红线（严禁违反）
1. **二进制库链接白名单**：仅链接 `third_party/ac79_min/lib/` 下的 5 个射频/蓝牙库：`wl_wifi.a`（或 `wl_wifi_sta.a`）、`wl_rf_common.a`、`wpasupplicant.a`、`hsm.a`、`btctrler.a`（`third_party/` 已被 `.gitignore` 忽略，**严禁提交进 Git**）。
2. **明确禁链库**：**严禁链接** `cpu.a`、`lwip_2_2_0.a`、`libmbedtls_3_4_0.a`。
3. **Flash 保护区**：**严禁修改** Bootloader（`< 0x6000`）、原厂 Bank 1（`0x006000..0x346000`）与尾部保留/`key_mac` 区（`0x7FE000..0x800000`）。自制固件仅刷入 Bank 2（`0x346000..0x780000`），`LittleFS` 严格限定在 `0x780000..0x7F0000`，`NVS/Preferences` 严格限定在 `0x7F0000..0x7FE000`。
4. **凭据与隐私规范**：**严禁在任何受 Git 追踪的源码/配置/文档中硬编码 Wi-Fi SSID/密码或本机个人绝对路径**；`build/`、`build-*/`、`.pio/`、`third_party/`、`.DS_Store` 严禁入库。

---

## 2. 已验证的硬件安全底座与按键操作

真机已刷入 **48 MHz 无 SDRAM 低温版 USB CDC Bootloader**，**Bootloader（`0x0000..0x6000`）与原厂 Bank 1（`0x006000..0x346000`）受双端保护**：

- **Bootloader 相对路径**：`../fm1-emulator/.cache/fm1-bootloader`（分支 `ac79-sdk`），镜像 `../fm1-emulator/.cache/fm1-bootloader/build/boot24k_new.bin`（`24576` B，SHA256：`f8c5a3e494412fd47f60fdefc683c741d6389f06820b23efdd18d6d8708c2757`）。
- **低温 CDC 与双态 USB 枚举**：
  - **Bootloader CDC 模式**：`SYS_CLK = HSB = LSB = 48 MHz`，`VID = 0x4C4A`、`PID = 0x4156`，节点 `/dev/cu.usbmodemWL8200011`。离开时自动恢复 `320 MHz` + SDRAM。
  - **应用态 USB CDC-ACM（`board/usb_cdc.c`）**：`VID = 0x4C4A`、`PID = 0x4157`，节点 `/dev/cu.usbmodemAC79APP11`，支持 **1200 bps `SET_LINE_CODING` 自动软复位进入 Bootloader**。

### 实体按键操作手册
| 目标模式 / 功能 | 操作方式 | 说明 |
| :--- | :--- | :--- |
| **自动免按键刷机（推荐）** | 保持应用态开机直连，运行 `pio run -t upload` 或 `make LLVM23=1 flash` | 自动 1200 bps 触碰切入 CDC Bootloader 并回跳新固件 |
| **手动进 CDC 刷机模式 A** | 关机按住 `K6`、`K9` 或 `K6+K9` 开机，听到枚举后**松手** | `stay.c` 先等按键释放再武装逃逸计时，不误跳 MaskROM |
| **手动进 CDC 刷机模式 B** | 长按电源键 `K11` **1.5–2 秒**即松手 | 严禁按超 8 秒，否则触发 `RESET=PB01_08_0` 硬件复位 |
| **切回原厂 Bank 1 救生艇** | 擦除 `0x346000` 起始 1 个 4 KiB 扇区 | 立即自动恢复 Bank 1 原厂小度固件 |
| **小智语音业务按键** | `K6`=通话/停止/打断、`K9`=循环音量、`K6+K9`=切换 `realtime/auto/manual`、`K11`=打印状态 | 同时支持串口命令 `k/a/m/v/u/o/f/n/c/r/w/s/b` |

---

## 3. 8 MiB SPI NOR 分区布局与已确认板级硬件

### 3.1 8 MiB Flash 分区布局（`8388608` B，扇区 `4096` B）
| Flash 偏移 | 长度 / 空间 | 用途 / 标志 | 访问规则 |
| :--- | :--- | :--- | :--- |
| `0x000000 .. 0x006000` | 24 KiB | `uboot.boot`（`0x00c0`）+ `isd_config.ini`（`0x5468`） | **严禁改动**（Bootloader 写保护） |
| `0x006000 .. 0x346000` | ~3.25 MiB | **Bank 1**：原厂可用固件（`app_dir_head`） | **始终保留不动，作为救生艇** |
| `0x346000 .. 0x780000` | ~4.22 MiB | **Bank 2**：自制开源固件区（`app_dir_head2`） | `tools/pack_app.py` 强制校验上限，刷写于此 |
| `0x780000 .. 0x7F0000` | 448 KiB（112 扇区） | **LittleFS 安全区**（`NORFLASH_FS_BASE`） | `.ram_code` + `vTaskSuspendAll()` 挂起 XIP 安全读写擦 |
| `0x7F0000 .. 0x7FE000` | 56 KiB（14 扇区） | **NVS / `Preferences` 安全区**（`NORFLASH_NVS_BASE`） | `.ram_code` + `vTaskSuspendAll()` 双扇区乒乓 CRC32 |
| `0x7FE000 .. 0x800000` | 8 KiB | 保留区 + `key_mac`（`0x7FF000..0x800000`） | **只读保留，禁止擦写** |

### 3.2 实机已确认的板级硬件要点
- **电源与锂电池稳压**：DCDC 1.4V + FreeRTOS Idle WFI；`PC0` 锁存供电、`PA8` 充电检测、`PA10`（SAR ADC ch2）电池分压。**实机必须接锂电池**：无电池时充电芯片震荡会导致 `vbat` 剧烈跳变并引起音频杂音。
- **实体按键（`PB1` / SAR ADC ch3）**：`K11` `<130`、`K6+K9` `130..239`、`K9` `240..359`、`K6` `360..599`、`NONE` `>=852`。
- **音频子系统**：
  - **DAC**：单声道 `DAC_L` + `PA4` 自动极性功放控制（含 `130 ms` 解静音建立延时），`DAC_DMA_LEN=960` / `PNS=320` / `GUARD=320`，支持 `Audio.flush()` 毫秒级静音打断。
  - **ADC**：支持单通道 `MIC1_P_N`（`PH8/PH9`）与双通道 `MIC1 + AUX3` 同步采样（供硬件 AEC 使用），初始化强制将同包合封引脚 `PH7` 设为模拟高阻态；SDRAM 环形缓冲严格采用无锁 SPSC 模型。
- **安全 GPIO 策略**：屏蔽 `PA4/PA8/PA10/PB1/PB8/PC0/PC5/PH4/PH6/PH7/PH8/PH9`；仅开放安全空闲脚 `PC1,2,6,7,8,9,10` 与 `PA0,1,2,3,5,6,7,9`。

---

## 4. 仓库分层结构与最新静态审计

### 4.1 关键模块映射
- `os/`：MIT FreeRTOS + `os/port/pi32v2/` + `os/osal/`。
- `board/`：`board.c`、`board_xiaodu.c`、`audio_codec.c`、`usb_cdc.c`、`norflash_nvs.c/.h`、`startup.S`、`bank2_xip.ld`（同时保留 `.ctors`、`.init_array`、`.ram_code`）。
- `net/`：`lwip/` + `lwip_port/`（含 `dhcps.c`）、`mbedtls/`（`v2.28.9`）+ `mbedtls_port/`、`wifi_glue.c`、`wifi_crypto.c`。
- `bt/`：`bt_glue.c`、`bt_lbuf.c`（BLE 控制器适配）。
- `audio/`：`opus/`（定点 `libopus 1.4`）+ `opus_port/config.h`。
- `fs/`：`littlefs/`（BSD-3-Clause）。
- `core/`：`cxx_compat/`、`cpp_runtime.cpp`、标准 `ArduinoCore-API` 基类与驱动（`BLE`、`WiFi`、`WiFiClientSecure`、`HTTPClient`、`WebServer`、`SNTP`、`LittleFS`、`Preferences`、`Audio`、`Mic`、`Button`、`Wire`、`SPI`、`HardwareSerial`、`Serial`）。
- `lib/`：`ac79-aec`、`ac79-kws`、`ac79-opus`、`ac79-websocket`、`ac79-wifimanager`。
- `platform/ac79/`：PlatformIO 本地平台定义、板级 Variant、`builder/main.py`（支持 `LLVM23` 原生与 Docker 两种后端，路径均采用相对默认值 + 环境变量覆盖）。
- `src/`：`XiaozhiClient.h/.cpp`、`llvm23_hw_verify.cpp`、`main.cpp`。

### 4.2 最新静态审计结论（`build-llvm23/`）
- `CLEAN_MAP_OK`：未链接任何禁链库（`cpu.a` / `lwip_2_2_0.a` / `libmbedtls_3_4_0.a`）。
- `__init_array_start` 保留全部 6 个全局构造项：`BLE.o`、`HardwareSerial.o`、`IPAddress.o`、`Serial.o`、`Wire.o`、`src/main.o`。
- `RAM_CODE_CLEAN`：`.ram_code` 零 `0x020xxxxx` Flash 调用。
- `CLEAN_SRC_OK`：源码与配置零硬编码 Wi-Fi 凭据、零本机个人路径。

---

## 5. 构建、烧录与审计常用命令

- **默认环境变量路径**（均可由命令行或环境变量覆盖）：
  - `LLVM23_DIR`：默认 `../LLVM/build`
  - `EMU_BIN` / `AC79_EMU_BIN`：默认 `../fm1-emulator/xiaodu`
  - `BOOT_BIN`：默认 `../fm1-emulator/.cache/fm1-bootloader/build/boot24k_new.bin`
  - `BASE_FLASH` / `AC79_BASE_FLASH`：默认 `../fm1-emulator/firmware/bb.bin`（PlatformIO 默认 `../fm1-emulator/.cache/bb.bin`）

```sh
# 1. PlatformIO 主流程（自动拉取 lib_deps + LLVM 23 原生编译打包 + 1200bps 一键刷写 Bank 2）
pio run
pio run -t upload
pio device monitor
pio run -t emu

# 2. 直接调用 Makefile（底层增量调试用）
make LLVM23=1 -j8 pack
make LLVM23=1 flash

# 3. 静态合规与隐私审计（LLVM 23 产物）
grep -E 'cpu\.a|lwip_2_2_0\.a|libmbedtls_3_4_0\.a' build-llvm23/app.map && echo "FAIL" || echo "CLEAN_MAP_OK"
grep -n -A 12 "__init_array_start" build-llvm23/app.map
../LLVM/build/bin/llvm-objdump -d -j .ram_code build-llvm23/app.elf | grep -E '0x0?20[0-9a-f]{5}' && echo "FAIL_FLASH_CALL" || echo "RAM_CODE_CLEAN"
```

---

## 6. 已知坑点与架构边界备忘

1. **Clang 4.0.1 `.ctors` vs LLVM 23 `.init_array`**：`board/bank2_xip.ld` 与 `core/cpp_runtime.cpp` 必须同时保留并执行 `.ctors` 和 `.init_array`，确保两种工具链的全局 C++ 构造对象都不会被 `--gc-sections` 丢弃。
2. **`wl_wifi*.a` 的 `wifi_get_mac()` 阻塞前提**：未调 `wifi_on()` 前调用 `wifi_get_mac()` 会死循环打印等待，`core/WiFi.cpp` 已做 `s_wifi_started` 保护。
3. **PA4 功放解静音建立时间**：Class-D 功放从静音切到使能存在约 100 ms 抗爆音斜坡，短提示音前必须保证 PA4 已提前解静音并等待 130 ms（已在 `core/Audio.cpp` 统一处理）。
4. **AEC 热路径禁止 64 位除法**：`AcousticEchoCanceller::process()` 内严禁引入 `int64_t` 除法（会拉入极慢的 `__divdi3` 并引发音频欠载），须维持当前纯 32 位定点实现。
5. **`.ram_code` 远跳与 SPSC 规则**：`norflash_nvs.c` 内部辅助函数须 `always_inline`，外部经 `volatile` 函数指针调用，调度器锁置于 Flash 外层；`audio_codec.c` ADC 环形缓冲严格遵守 SPSC 读写所有权。
6. **跨线程打断状态机**：`mbedtls` / `WebSocketClient` 独占 `arduino_app` 线程；跨线程打断用单调序列号 `abort_seq_` + 哨兵包 + `accept_rx_audio_` 门控。
7. **`cdc_flash.py` `touch_1200()`**：macOS 断连时 `tcflush()` 抛出 `termios.error`，必须捕获 `(OSError, termios.error)`。

---

## 7. `xiaodu` 模拟器（`../fm1-emulator`）待优化清单

1. **[P0] 补齐 PI32v2 `r3` 寄存器循环移位指令 `0xe1cc` 解码**：解决 `libopus` `silk_lin2log()` 在模拟器中报 `unsupported instruction 0xe1cc` 退出的问题。
2. **[P1] 补齐系统控制寄存器 `0x0001000c` 的 SFR 硬件模型**：消除冷启动 `[sfr-stub]` 告警。
3. **[P1] 无头回归模式增强**：支持 `--stdin-cmd` 串口命令注入、关键字/超时自动退出码返回，实现 Bootloader + NVS + Opus + LittleFS 全离线回归。
4. **[P2] 端到端语音流注入与 SoftAP 仿真**：支持向模拟 `MIC1` 注入 16 kHz PCM/WAV 测试语音及 SoftAP 基础仿真。

---

## 8. 后续待办路线（TODO）

1. **小智整机体验完善**：
   - **唯一设备 MAC**：将 `net/wifi_glue.c` 中固定的 `02:11:22:33:44:55` 替换为读取板级 `key_mac` 或 NVS 持久化唯一随机单播 MAC，便于绑定个人专属小智后台。
   - **设备端 MCP 语音控制**：接入小智 MCP 工具调用，支持语音调音量、查电量、切监听模式（`realtime`/`auto`/`manual`）与查设备状态。
   - **状态反馈与掉电记忆**：将音量档位、默认监听模式持久化至 NVS，并补全 LED / 提示音状态指示。
2. **免编译配网与外设收尾**：
   - **SoftAP + DHCP 实机验收**：端到端验证 `WiFiManager` + `net/lwip_port/dhcps.c` 手机直连 `192.168.1.1` 网页配网流程。
   - **`HardwareSerial` 引脚复用**（`core/HardwareSerial.cpp`）：在 `begin(baud, config, rx_pin, tx_pin)` 中补齐 WL82 `IOMAP` UART1/UART2 管脚映射与可选 RX 中断队列。
3. **算力与功耗优化**：
   - **`KwsFrontend` 接入 `copex`**：将唤醒词前端对数运算替换为硬件 `ac79_fix_ln_q24`。
   - **热点模块局部 `-O2`**：为 `lib/ac79-aec` 与 `audio/opus` 单独启用 `-O2` 编译以进一步降低语音链路 CPU 负载。
4. **模拟器与工程化**：
   - 推进第 7 节 `xiaodu` 模拟器指令补齐与无头回归脚本。
   - 将 `platform/ac79/builder/main.py` 进阶为原生 PlatformIO SCons LDF。
