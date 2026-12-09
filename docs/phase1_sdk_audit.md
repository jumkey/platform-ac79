# Phase 1 审计报告：`fw-AC79_AIoT_SDK` 精简与未定义符号清单

本报告记录 AC791N（WL82）开源底座改造 **Phase 1** 的执行结果：上游官方 SDK 拉取、**Wi-Fi + 双模蓝牙（BLE + BR/EDR）+ 音频（DAC 放音 / Mic ADC 录音）** 最小子集提取、Docker 工具链符号格式验证，以及必需闭源二进制 `.a` 库的完整未定义外部符号清单审计。

---

## 1. 上游 SDK 来源与精简统计

- **上游仓库**：`https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git`（注：`github.com/Jieli-Tech/fw-AC79_AIoT_SDK` 不可公开访问，官方主仓库托管于 Gitee）
- **分支与版本**：`release/AC79NN_SDK_V1.2.0`
- **Commit**：`0617f4cc09685332aaf1104893718291c54ee5bb`（`2026-10-27 16:42:15 +0800`）
- **本地路径**（均已被 `.gitignore` 忽略，不入本仓库 Git）：
  - 完整 SDK 镜像：`third_party/fw-AC79_AIoT_SDK/`（磁盘占用 **`1.0 GiB`**）
  - 精简提取子集：`third_party/ac79_min/`（由 [`tools/extract_sdk.py`](../tools/extract_sdk.py) 自动生成，共 **`381` 个文件 / `20.63 MiB`（`du -sh` 22M）**，体积缩减约 **97.9%**）

### 1.1 保留的闭源二进制库（`third_party/ac79_min/lib/`）

| 二进制库 | 大小 (Bytes) | `.o` 数量 | 已定义符号 | 自缺外部符号 | 角色与保留原因 |
| :--- | ---: | ---: | ---: | ---: | :--- |
| `wl_rf_common.a` | `290,358` | 14 | 211 | 91 | WL82 自研射频校准、PHY/MAC 初始化与低功耗基带 |
| `wl_wifi_sta.a` | `5,821,440` | 91 | 1,374 | 125 | WL82 Wi-Fi STA / Monitor / SmartConfig 驱动与 MAC 协议栈（与 `apps/wifi_story_machine` 最小配置一致） |
| `wpasupplicant.a` | `2,344,470` | 43 | 609 | 56 | WPA / WPA2 认证状态机（被 `wl_wifi_sta.a` 强依赖） |
| `hsm.a` | `24,104` | 3 | 26 | 2 | 分层状态机（`HSM_Create` / `HSM_Run` / `HSM_Tran` 等，被 `wl_wifi_sta.a` 强依赖） |
| `btctrler.a` | `4,596,148` | 107 | 2,049 | 304 | WL82 双模蓝牙 Controller（BLE LL + BR/EDR LMP/Baseband + HCI + Wi-Fi/BT 共存） |
| `btstack.a` | `2,787,094` | 72 | 1,330 | 301 | 双模蓝牙 Host 协议栈（L2CAP/ATT/GATT/SM/GAP/SDP/RFCOMM/A2DP/AVRCP/HFP/HID/SPP） |
| `crypto_toolbox_Osize.a` | `365,802` | 13 | 185 | 9 | 蓝牙配对与加密工具箱（uECC/ECDH/AES-CMAC/SHA256，被 `btctrler`/`btstack` 依赖） |
| `lib_ccm_aes.a` | `27,672` | 4 | 10 | 2 | AES-CCM 软件/硬件桥接（被 `btctrler.a` 依赖） |
| `cpu.a` | `2,928,688` | 80（审计核心 48） | 763（核心） | 157（核心） | WL82 SoC 外设底座：**包含硬件 DAC（`dac.c.o`）、Mic ADC（`adc.c.o`）、Wi-Fi/RF 共存（`wlc.c.o`）**，以及启动汇编、时钟、GPIO、UART、DMA、SDRAM、SFC、P33、AES/SHA 硬件驱动 |

> [!IMPORTANT]
> **音频 DAC / ADC 驱动与无线选型关键结论**：
> 1. **音频 DAC / ADC 归属**：WL82 底层 **喇叭 DAC 驱动（`dac.c.o`）** 与 **麦克风 ADC 驱动（`adc.c.o`）** 均位于 **`cpu.a`** 中，直接通过 `dac_open`/`dac_on`/`dac_set_data_handler` 与 `adc_open`/`adc_start`/`adc_set_data_handler` 向应用层提供 DMA 中断回调，**不依赖 `audio_server.a` 或 `system.a` 的 `server_core`**。`audio_server.a`（`1.6 MiB`，58 个 `.o`，119 定义 vs 177 未定义）属于上层编解码与流媒体调度中间件，已从最小底座中剥离。
> 2. **蓝牙接入合规与架构提醒**：`btctrler.a` 为杰理 WL82 自研控制器，而 `btstack.a` 基于 BlueKitchen BTstack 架构（见 `HANDOVER.md` §1.3，存在商业许可限制）；保留两者可快速验证 BLE/BR/EDR，后续若要纯开源 Host，也可仅保留 `btctrler.a` 并通过 HCI 替换为 Apache-2.0 NimBLE。另外链接蓝牙需在 `sdk.ld` 中包含 `include_lib/btctrler/btctler_lib*.ld` 与 `include_lib/btstack/btstack_lib*.ld` 区段（例如 `acl_rx_pool`、`acl_tx_pool`、`bt_sleep`、`sdp_record_item`、`a2dp_*`）。
> 3. **Wi-Fi AP 对比（`wl_wifi.a` vs `wl_wifi_sta.a`）**：`wl_wifi.a`（`7.7 MiB`，108 个 `.o`）仅在 `wl_wifi_sta.a` 上增加 AP/P2P 模块，两者所需的 OS 内核原语完全相同。

### 1.2 同步保留的编译器运行时与头文件/参考源码

- `third_party/ac79_min/newlib/`：PI32v2 工具链标准 C 运行时（`libc.a`、`libm.a`、`libcompiler_rt.a`）及头文件。
- `third_party/ac79_min/include/`：WL82 寄存器/外设头文件（已剔除 `isc`/`imc`/`imd`/`imr`/`imb`/`osd`/`jpeg_*`/`usb`/`uvc`）、`net/wifi/`、`btctrler/`、`btstack/`（已剔除 `third_party/rcsp/`）、`system/generic/`、`system/os/os_api.h` 等（已剔除闭源目标 `FreeRTOS/`、`POSIX/`、`ucos_ii.h`）。
- `third_party/ac79_min/cpu/wl82/` 与 `third_party/ac79_min/ref/`：`setup.c`、`debug.c`、`port_waked_up.c`、`key/adc_api.c`、`sdk_ld*.c` 链接脚本模板，以及 `wifi_conf.c` / `lib_system_config.c`。

### 1.3 已剥离模块

- **摄像头 / 视频 / ISP**：`video_rec_server.a`、`video_dec_server.a`、`stream_media_server.a`、`img_stitch.a`、`enc_qr_code.a`、`libqrcode.a`、`libjlsp_facedet_simd.a`；链接时通过 LTO 自动跳过 `cpu.a` 内 32 个视频/LCD/USB `.o`。
- **显示屏 / UI / LVGL**：`ui.a`、`ui_draw.a`、`font.a`、`res.a`、`led_ui_server.a`、`ui_project/`。
- **蓝牙 Mesh / 厂商扩展**：`rcsp_stack.a`、`lib_sig_mesh.a`、`lib_sbc_eng.a`、`lib_esco_repair.a`、`include_lib/utils/btmesh/`。
- **外置 Wi-Fi 与云端/AI Demo**：`ext_wifi_dev.a`、`rtl8822*.a`、`libaicwifi.a`、`ai_server.a`、`libmatter.a`、`libduer-device.a`、`libdui.a`、`libtencent.a`、`libVolcEngineRTCLite.a`、`apps/` 下全部原厂业务 demo。
- **待替换的系统/协议栈二进制**：`system.a`（原厂 FreeRTOS + OSAL + `malloc` + `server_core`）、`lwip_*.a`、`libmbedtls_*.a`、`wolfssl.a`。

---

## 2. 工具链与二进制格式审计结论

使用 Docker 镜像 `jieli-pi32v2`（`--platform linux/amd64`）验证：

1. **归档成员格式为 LLVM Bitcode（LTO IR）**：直接运行 `/opt/jieli/pi32v2/bin/nm` 会报 `File format not recognized`（仅 `version.z.o` 为原生 ELF）。
2. **正确符号导出命令**：必须挂载 Gold LTO 插件 `/opt/jieli/common/bin/LLVMgold.so`：
   ```bash
   /opt/jieli/pi32v2/bin/nm --plugin /opt/jieli/common/bin/LLVMgold.so <archive.a>
   ```
3. **Phase 2 构建要求**：编译开源底座时必须保留 `-target pi32v2 -mcpu=r3 -flto` 并通过 `/opt/jieli/pi32v2/bin/lto-wrapper` 链接，以与 9 个 `.a` 互通 LTO 并自动死代码消除 `cpu.a` 中的视频/LCD/USB 成员。

---

## 3. 未定义外部符号总览（Wi-Fi + 双模蓝牙 + 音频核心集）

由 [`tools/audit_symbols.py`](../tools/audit_symbols.py) 对保留的 9 个核心库（含 `cpu.a` 的 48 个核心 `.o`）进行联合解析，内部共定义 **`6,541`** 个符号，跨库后剩余 **`543`** 个未定义外部符号。

| 分类 | 符号数 | 相比仅 Wi-Fi+音频增量 | Phase 2 解决策略 |
| :--- | ---: | ---: | :--- |
| 1. OS 内核 / RTOS 原语（OSAL） | **54** | **+11** | 由开源 FreeRTOS PI32v2 移植 + `os/osal/` 薄桥接层实现 |
| 2. 中断、异常与启动/链接器符号 | **74** | +31 | 由自定义 `sdk.ld`（含 `btctler_lib*.ld`/`btstack_lib*.ld`）+ 中断分发实现 |
| 3. 内存分配、缓冲、标准 C 与断言 | **70** | +20 | 对接 FreeRTOS Heap + `newlib` (`libc.a`/`libm.a`) + `lbuf`/`cbuf` |
| 4. 网络协议栈与 TLS/加密（LwIP / mbedTLS） | **16** | +2 | 对接开源 LwIP 2.2.0 适配胶水 + mbedTLS AES/SHA256 |
| 5. 无线（Wi-Fi + BT）板级配置、事件与 NVM | **189** | +125 | 提供最小 `wifi_conf.c` / `lib_btctrler_config.c` / `bt_event` / `syscfg` 适配 |
| 6. 日志标签与调试输出 | **140** | +87 | 对接 UART `printf`/`puts`/`log_print` 与静态 `log_tag_const_*` 开关 |
| **合计** | **543** | **+276** | — |

---

## 4. 分类未定义符号清单

### 4.1 OS 内核 / RTOS 原语（54 个 = Wi-Fi/音频 43 个 + 蓝牙新增 11 个）

> [!NOTE]
> 1. `include_lib/system/os/os_type.h` 中 `typedef StaticSemaphore_t OS_SEM, OS_MUTEX;`，`.a` 库按值内嵌 `OS_SEM`/`OS_MUTEX`，故 Phase 2 定义的大小不得超过 SDK `FreeRTOS.h` 中 `StaticQueue_t` 的尺寸。
> 2. 蓝牙主要引入了 `task_create`/`task_kill`、`os_taskq_pend`/`os_taskq_post_type`（用于 `btctrler` 和 `btstack` 主线程事件循环）以及 `sys_timer_add`/`sys_timeout_add`/`sys_timer_modify`/`sys_timer_re_run` 等定时器扩展接口。

#### A. 任务、线程与任务消息队列（12 个，含蓝牙新增 4 个 `[BT]`）

| 符号 | 需求库（及 `cpu.a` 核心 `.o`） | 原提供方 | C 原型 / 说明 |
| :--- | :--- | :--- | :--- |
| `thread_fork` | `wl_rf_common`, `wl_wifi_sta` | `system.a` | `int thread_fork(const char *name, int prio, int stk_size, u32 q_size, int *pid, void (*func)(void *), void *parm);` |
| `thread_kill` | `wl_rf_common`, `wl_wifi_sta` | `system.a` | `void thread_kill(volatile int *pid, enum kill_mode mode);` |
| `thread_rpc` | `wl_wifi_sta` | `system.a` | `int thread_rpc(int (*cond)(void), const char *name, int prio, int stk_size, u32 q_size, int *pid, void (*func)(void *), void *parm, void (*cb)(void *), void *cb_parm);` |
| `task_create` `[BT]` | `btctrler`, `btstack` | `system.a` | `int task_create(void (*task)(void *p), void *p, const char *name);` |
| `task_kill` `[BT]` | `btctrler`, `btstack` | `system.a` | `int task_kill(const char *name);` |
| `os_taskq_pend` `[BT]` | `btctrler`, `btstack` | `system.a` | `int os_taskq_pend(const char *fmt, int *argv, int argc);` |
| `os_taskq_post_type` `[BT]` | `btctrler`, `btstack` | `system.a` | `int os_taskq_post_type(const char *name, int type, int argc, int *argv);`（**需支持 ISR 安全投递**） |
| `os_current_task` | `btctrler`, `btstack`, `wl_wifi_sta` | `system.a` | `const char *os_current_task(void);` |
| `os_current_task_rom` | `btctrler`, `btstack`, `cpu`, `crypto_toolbox_Osize`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `const char *os_current_task_rom(void);` |
| `os_task_yield` | `wl_wifi_sta` | `system.a` | `void os_task_yield(void);` |
| `vPortYield` | `wl_rf_common` | `system.a` | `void vPortYield(void);` |
| `cpu1_run_flag` | `cpu` (`power_hw.c.o`, `vm_sfc.c.o`) | `system.a` | `volatile char cpu1_run_flag;` |

#### B. 信号量与互斥锁（10 个）

| 符号 | 需求库（及 `cpu.a` 核心 `.o`） | 原提供方 | C 原型 / 说明 |
| :--- | :--- | :--- | :--- |
| `os_sem_create` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `int os_sem_create(OS_SEM *sem, int cnt);` |
| `os_sem_del` | `cpu`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `int os_sem_del(OS_SEM *sem, int force);` |
| `os_sem_pend` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `int os_sem_pend(OS_SEM *sem, int timeout);`（1 tick = 10 ms，`0` = 永久等待） |
| `os_sem_post` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `int os_sem_post(OS_SEM *sem);`（**必须支持 ISR 内调用**） |
| `os_sem_set` | `btctrler`, `cpu`, `wl_wifi_sta` | `system.a` | `int os_sem_set(OS_SEM *sem, u16 cnt);` |
| `os_mutex_create` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `system.a` | `int os_mutex_create(OS_MUTEX *mutex);` |
| `os_mutex_del` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `system.a` | `int os_mutex_del(OS_MUTEX *mutex, int force);` |
| `os_mutex_pend` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `system.a` | `int os_mutex_pend(OS_MUTEX *mutex, int timeout);` |
| `os_mutex_post` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `system.a` | `int os_mutex_post(OS_MUTEX *mutex);` |
| `os_mutex_valid` | `wl_wifi_sta` | `system.a` | `int os_mutex_valid(OS_MUTEX *mutex);` |

#### C. 延时、定时器与时间基准（24 个，含蓝牙新增 7 个 `[BT]`）

| 符号 | 需求库（及 `cpu.a` 核心 `.o`） | 原提供方 | C 原型 / 说明 |
| :--- | :--- | :--- | :--- |
| `os_time_dly` | `btctrler`, `btstack`, `cpu`, `wl_rf_common`, `wl_wifi_sta` | `system.a` | `void os_time_dly(int time_tick);` |
| `msleep` / `mdelay` / `udelay` | `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `system.a` | `void msleep(unsigned int ms);` / `mdelay` / `udelay` |
| `jiffies` / `jiffies_unit` | `cpu`, `wl_rf_common`, `wl_wifi_sta`, `wpasupplicant` | `init.c` / `system.a` | `extern volatile unsigned long jiffies;` / `u32 jiffies_unit;` |
| `time_lapse` | `wl_rf_common`, `wl_wifi_sta` | `common_lib.a` | `unsigned int time_lapse(unsigned int *handle, unsigned int time_out);` |
| `sys_timer_add` `[BT]` | `btctrler`, `btstack` | `system.a` | `u16 sys_timer_add(void *priv, void (*func)(void *priv), u32 msec);` |
| `sys_timeout_add` `[BT]` | `btctrler`, `btstack` | `system.a` | `u16 sys_timeout_add(void *priv, void (*func)(void *priv), u32 msec);` |
| `sys_timer_add_to_task` | `cpu`, `wl_rf_common` | `system.a` | `u16 sys_timer_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);` |
| `sys_timeout_add_to_task` | `cpu`, `wl_rf_common` | `system.a` | `u16 sys_timeout_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);` |
| `sys_timer_del` | `btctrler`, `btstack`, `wl_rf_common` | `system.a` | `void sys_timer_del(u16 id);` |
| `sys_timeout_del` `[BT]` | `btctrler`, `btstack` | `system.a` | `void sys_timeout_del(u16 id);` |
| `sys_timer_modify` `[BT]` | `btctrler`, `btstack` | `system.a` | `int sys_timer_modify(u16 id, u32 msec);` |
| `sys_timer_re_run` `[BT]` | `btctrler` | `system.a` | `void sys_timer_re_run(u16 id);` |
| `sys_timer_get_user_data` `[BT]` | `btctrler` | `system.a` | `void *sys_timer_get_user_data(u16 id);` |
| `sys_timer_set_user_data` `[BT]` | `btctrler` | `system.a` | `void sys_timer_set_user_data(u16 id, void *priv);` |
| `sys_timer_get_ms` | `btctrler`, `wl_rf_common` | `system.a` | `u32 sys_timer_get_ms(void);` |
| `usr_timer_add` / `usr_timeout_add` | `btctrler`, `cpu` (`dac.c.o`, `rtc.c.o`), `wl_rf_common` | `system.a` | `u16 usr_timer_add(...)` / `u16 usr_timeout_add(...)` |
| `usr_timer_del` / `usr_timeout_del` | `btctrler`, `cpu` (`dac.c.o`), `wl_rf_common` | `system.a` | `void usr_timer_del(u16 id);` / `void usr_timeout_del(u16 id);` |
| `usr_timer_schedule` / `sys_usec_timer_schedule` | `cpu` (`timer.c.o`) | `system.a` | 硬件定时器 ISR 调度入口 |

#### D. 临界区与低功耗标志（8 个）

| 符号 | 需求库（及 `cpu.a` 核心 `.o`） | 原提供方 | C 原型 / 说明 |
| :--- | :--- | :--- | :--- |
| `__local_irq_disable` / `enable` / `lock_cnt` | `btctrler`, `btstack`, `cpu`, `wl_wifi_sta` | `init.c` | 嵌套开关中断与计数 |
| `local_irq_disable` / `enable` | `btctrler`, `btstack`, `cpu`, `wl_rf_common` | `init.c` | 任务/端口层开关中断 |
| `sys_local_irq_disable` / `enable` | `btctrler`, `cpu`, `wl_wifi_sta` | `init.c` | 系统临界区开关中断 |
| `sys_low_power_enable` | `cpu` (`power_hw.c.o`) | `system.a` | 低功耗总开关常量 |

---

### 4.2 中断、异常与启动/链接器符号（74 个 = 原 43 个 + 蓝牙新增 31 个）

- **中断控制（7 个）**：`request_irq`、`unrequest_irq`、`cpu_in_irq`、`cpu_irq_disabled`，以及蓝牙新增的 `bit_clr_ie`、`bit_set_ie`、`irq_read`（见 `include_lib/driver/cpu/wl82/asm/hwi.h`）。
- **启动/异常/底层硬件钩子（17 个）**：`main`、`cpu1_main`、`exception_analyze`、`isr_check_key`、`memory_init`、`mkey_entry_addr`、`mkey_dummy_func`、`update_result_get`、`nvram_jumpaddr_set`、`nvram_signature_set`、`maskrom_version`、`_reboot_start`、`norflash_write_cpu_unhold`、`norflash_write_readback_check_en`、`spi_cache_way_switch`、`bt_sfr_pop`、`UPDATA_BREDR_BASE_BEG` / `__BT_UPDATA_JUMP`。
- **链接脚本区段符号（50 个）**：
  - 基础/`cpu.a`（25 个）：`bss_begin`/`bss_size`、`data_lma`/`data_size`/`data_vma`、`_ram0_*`、`_SPI_CODE_*`、`cache_ram_*`、`FREE_DACHE_WAY`/`FREE_IACHE_WAY`、`clock_critical_handler_*`、`device_node_*`、`lp_target_*`。
  - 蓝牙区段（25 个，定义于 `btctler_lib*.ld` / `btstack_lib*.ld`）：`acl_rx_pool`/`end`、`acl_tx_pool`/`end`、`tws_bulk_pool`/`end`、`bt_sleep_begin`/`end`、`sdp_record_item_begin`/`end`、`a2dp_event_handler_*`、`a2dp_sink_media_*`、`a2dp_source_media_codec_*`、`tws_func_stub_*`、`tws_sync_call_*`、`tws_sync_channel_*`。

---

### 4.3 内存分配、环形缓冲、标准 C 与断言（70 个 = 原 50 个 + 蓝牙新增 20 个）

- **堆内存（11 个）**：`malloc`、`free`、`zalloc`、`calloc`、`realloc`、`ram_malloc`、`ram_free`、`vmalloc`、`kfree`、`kzalloc`、`xPortGetPhysiceMemorySize`（蓝牙新增，查询物理剩余堆大小）。注：`ram_malloc` 需从片内 `ram0` 分配。
- **`lbuf` / `cbuf` 缓冲管理（20 个）**：
  - `src.c.o` 使用 `cbuf_read_alloc`/`cbuf_read_updata`/`cbuf_write_alloc`/`cbuf_write_updata`。
  - `btctrler.a`/`btstack.a` 新增 `cbuf_init`/`cbuf_clear`/`cbuf_get_data_size`/`cbuf_read`/`cbuf_write`（5 个）以及 `lbuf_init`/`lbuf_alloc`/`lbuf_realloc`/`lbuf_free`/`lbuf_free_check`/`lbuf_free_space`/`lbuf_avaliable`/`lbuf_inc_ref`/`lbuf_real_size`/`lbuf_state`/`lbuf_dump`（11 个），均可在 Phase 2 直接复用或轻量实现。
- **标准 C / 数学 / 断言（39 个）**：`libc.a`（25 个）+ `libm.a`（`ceil`）+ `common_lib.a`（`sscanf`, `strdup`, `simple_strtol`, `localtime_r`, `mktime`, `local_time_init_flag`）+ `system.a`（`ASCII_StrCmp`, `ASCII_IntToStr`, `ASCII_StrToInt`）+ `sys_memcpy_swap` + `cpu_assert_debug`/`__assert_func`/`abort`。

---

### 4.4 网络协议栈与 TLS / 加密（16 个 = 原 14 个 + 蓝牙新增 2 个）

- **Wi-Fi LwIP / mbedTLS（14 个）**：`Init_LwIP`、`Unint_LwIP`、`lwip_netif_set_up`、`lwip_renew`、`lwip_dhcp_release_and_stop`、`dhcps_init`、`dhcps_uninit`、`if_indextoname`、`if_nametoindex`、`mbedtls_aes_init`/`free`/`setkey_dec`/`crypt_cbc`、`hmac_sha256`。
- **蓝牙网络（PAN/BNEP）新增（2 个）**：`bt_ethernetif_input`、`lwip_netif_remove`（若首期不启用蓝牙 PAN 网卡可提供空桩）。

---

### 4.5 无线（Wi-Fi + 蓝牙）板级配置、事件与 NVM（189 个 = 原 64 个 + 蓝牙新增 125 个）

- **NVM 与存储（4 个）**：`syscfg_read`、`syscfg_write`（DAC trim / Wi-Fi / 蓝牙配对链路密钥）、`bt_vm_interface`、`sdfile_get_disk_capacity`。
- **Wi-Fi 参数与硬件桩（62 个）**：`wifi_conf.c`（51 个，含 `wl_rfd_ram_lut`、`GET_WL_STA_DAT`、`wifi_get_*` 等）、`adc_api.c`（`adc_add_sample_ch`/`adc_get_value`/`adc_get_voltage`）、`sd.c.o`/`rtc.c.o`/`clock.c.o`/`gpcnt.c.o` 桩（8 个）。
- **蓝牙控制器/协议栈配置与事件（123 个）**：
  - 核心事件与初始化：`bt_event_notify`（来自 `event.a`）、`bt_ble_init`、`bt_band_sw`、`sdk_version_info_get`、`lmp_ch_update_resume_hdl`、`wfdet_ble_negotiation`/`wfdet_ble_process`/`wifi_det_change_channel_classification`（Wi-Fi/BLE 射频共存协商）。
  - 配置项与静态变量（参考 `apps/common/config/log_config/lib_btctrler_config.c` 与 `lib_btstack_config.c`）：`config_btctler_*`、`CONFIG_*`、`config_le_*`、`btstack_*`、`hci_*`、`ll_*`、`bredr_*`、`tws_*` 等。若首期只开 BLE（或经典蓝牙 A2DP/SPP），未使用的 Profile/TWS/LE-Audio BIG 符号可由配置开关控制或置空桩。

---

### 4.6 日志输出与杂项（140 个 = 原 53 个 + 蓝牙新增 87 个）

- **格式化输出与全局开关（12 个）**：`printf`、`puts`、`putchar`、`put_buf`、`printf_buf`、`snprintf`、`sprintf`、`vsnprintf`、`log_print`、`config_asser`、`port_wakeup_reg`/`unreg`。
- **模块日志标签常量 `log_tag_const_*`（128 个）**：原外设/Wi-Fi 41 个 + 蓝牙 `LL`/`LMP`/`HCI`/`TWS`/`MESH`/`RF`/`APP` 等 87 个（均可在 `log_tags.c` 统一定义）。

---

## 5. Phase 2 实施建议与增量路径

1. **分步点亮（保持低风险递进）**：
   - **Stage A（最小冷启动）**：仅接通 FreeRTOS 调度/SysTick/中断 + UART `printf` + `malloc` + `sdk.ld`，先在模拟器与真机 Bank 2（`0x346000`）跑通冷启动。
   - **Stage B（Audio DAC/ADC + Wi-Fi STA）**：补齐 Wi-Fi+音频所需的 43 个 OSAL 原语 + `ram_malloc` + `wifi_conf.c` + LwIP 7 个钩子 + mbedTLS AES，即可独立跑通联网、喇叭放音与 Mic 录音。
   - **Stage C（激活双模蓝牙）**：在 OSAL 中补齐蓝牙新增的 **11 个 OSAL 原语**（`task_create`/`task_kill`、`os_taskq_pend`/`os_taskq_post_type`、`sys_timer_add`/`sys_timeout_add`/`sys_timeout_del`/`sys_timer_modify`/`sys_timer_re_run`/`sys_timer_get_user_data`/`sys_timer_set_user_data`）、`lbuf`/`cbuf`、`btctler_lib*.ld`/`btstack_lib*.ld` 链接段及 `lib_btctrler_config.c`/`bt_event_notify`，即可拉起 BLE/BR/EDR。
2. **关键踩坑预警**：
   - `OS_SEM` / `OS_MUTEX` 尺寸必须兼容 SDK 编译期 `StaticSemaphore_t`；`os_sem_post` 与 `os_taskq_post_type` 必须识别 ISR 上下文（`cpu_in_irq()`）并切换 `FromISR` API。
   - `ram_malloc` 必须从片内 `ram0`（`0x1c00000` 段）分配，不可落入外部 SDRAM。
   - `btctrler` 默认包含 TWS/LE-Audio 等引用，Phase 2 需从 `apps/common/config/log_config/lib_btctrler_config.c` 与 `apps/demo/demo_ble/` 对齐关闭无需的特性开关，避免误拉入 `tws_*`/`big_*` 运行时开销。
