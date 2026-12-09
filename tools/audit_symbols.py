#!/usr/bin/env python3
"""Audit undefined external symbols of the pruned AC79 SDK libraries.

Parses symbol tables dumped from `jieli-pi32v2` (`nm --plugin LLVMgold.so`)
in `build/nm_dumps/*.nm`, cross-references unresolved symbols against the
full SDK libraries and `include_lib/` headers, categorizes every external
dependency, and writes `build/phase1_symbol_audit.json`.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
from collections import defaultdict
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parent.parent
SDK_DIR = REPO_ROOT / "third_party" / "fw-AC79_AIoT_SDK"
MIN_DIR = REPO_ROOT / "third_party" / "ac79_min"
DUMP_DIR = REPO_ROOT / "build" / "nm_dumps"
OUT_JSON = REPO_ROOT / "build" / "phase1_symbol_audit.json"

BASELINE_WIFI_AUDIO_LIBS = (
    "wl_rf_common",
    "wl_wifi_sta",
    "wpasupplicant",
    "hsm",
    "cpu",
)

RETAINED_LIBS = (
    "wl_rf_common",
    "wl_wifi_sta",
    "wpasupplicant",
    "hsm",
    "btctrler",
    "btstack",
    "crypto_toolbox_Osize",
    "lib_ccm_aes",
    "cpu",
)

# Reference libraries in build/nm_dumps used only to identify original providers
REFERENCE_LIBS = (
    "system",
    "lwip_2_2_0",
    "libmbedtls_3_4_0",
    "common_lib",
    "cfg_tool",
    "event",
    "fs",
    "update",
    "ext_wifi_dev",
    "audio_server",
    "libc",
    "libm",
    "libcompiler_rt",
)

# Unreferenced video/camera/LCD/USB/subdevice objects inside cpu.a
CPU_EXCLUDED_OBJ_PREFIXES = (
    "camera_",
    "descriptor",
    "emi",
    "fbmem",
    "image_encode",
    "imd",
    "isc",
    "jpeg_",
    "osd",
    "otg",
    "pap",
    "sdx_",
    "subdevice_",
    "usb",
    "video",
)

# Known C prototype / header notes for critical OSAL & IRQ symbols
OSAL_NOTES = {
    "os_current_task": ("include_lib/system/os/os_api.h", "const char *os_current_task(void);"),
    "os_current_task_rom": ("include_lib/driver/cpu/wl82/asm/cpu.h", "const char *os_current_task_rom(void);"),
    "os_task_yield": ("include_lib/system/os/os_api.h", "void os_task_yield(void); // maps to vPortYield()"),
    "os_task_del_req": ("include_lib/system/os/os_api.h", "int os_task_del_req(const char *name);"),
    "os_task_del_res": ("include_lib/system/os/os_api.h", "int os_task_del_res(const char *name);"),
    "os_task_pend": ("include_lib/system/os/os_api.h", "int os_task_pend(const char *fmt, int *argv, int argc);"),
    "os_taskq_pend": ("include_lib/system/os/os_api.h", "int os_taskq_pend(const char *fmt, int *argv, int argc);"),
    "os_taskq_post_msg": ("include_lib/system/os/os_api.h", "int os_taskq_post_msg(const char *name, int argc, ...);"),
    "os_taskq_post_type": ("include_lib/system/os/os_api.h", "int os_taskq_post_type(const char *name, int type, int argc, int *argv);"),
    "os_time_dly": ("include_lib/system/os/os_api.h", "void os_time_dly(int time_tick); // 1 tick = 10 ms"),
    "os_sem_create": ("include_lib/system/os/os_api.h", "int os_sem_create(OS_SEM *sem, int cnt);"),
    "os_sem_del": ("include_lib/system/os/os_api.h", "int os_sem_del(OS_SEM *sem, int force);"),
    "os_sem_pend": ("include_lib/system/os/os_api.h", "int os_sem_pend(OS_SEM *sem, int timeout);"),
    "os_sem_post": ("include_lib/system/os/os_api.h", "int os_sem_post(OS_SEM *sem);"),
    "os_sem_set": ("include_lib/system/os/os_api.h", "int os_sem_set(OS_SEM *sem, u16 cnt);"),
    "os_sem_query": ("include_lib/system/os/os_api.h", "int os_sem_query(OS_SEM *sem);"),
    "os_sem_valid": ("include_lib/system/os/os_api.h", "int os_sem_valid(OS_SEM *sem);"),
    "os_mutex_create": ("include_lib/system/os/os_api.h", "int os_mutex_create(OS_MUTEX *mutex);"),
    "os_mutex_del": ("include_lib/system/os/os_api.h", "int os_mutex_del(OS_MUTEX *mutex, int force);"),
    "os_mutex_pend": ("include_lib/system/os/os_api.h", "int os_mutex_pend(OS_MUTEX *mutex, int timeout);"),
    "os_mutex_post": ("include_lib/system/os/os_api.h", "int os_mutex_post(OS_MUTEX *mutex);"),
    "os_mutex_valid": ("include_lib/system/os/os_api.h", "int os_mutex_valid(OS_MUTEX *mutex);"),
    "thread_fork": ("include_lib/system/os/os_api.h", "int thread_fork(const char *name, int prio, int stk_size, u32 q_size, int *pid, void (*func)(void *), void *parm);"),
    "thread_kill": ("include_lib/system/os/os_api.h", "void thread_kill(volatile int *pid, enum kill_mode mode);"),
    "thread_rpc": ("include_lib/system/os/os_api.h", "int thread_rpc(int (*cond)(void), const char *name, int prio, int stk_size, u32 q_size, int *pid, void (*func)(void *), void *parm, void (*cb)(void *), void *cb_parm);"),
    "task_create": ("include_lib/system/task.h", "int task_create(void (*task)(void *p), void *p, const char *name);"),
    "task_kill": ("include_lib/system/task.h", "int task_kill(const char *name);"),
    "vPortYield": ("include_lib/system/os/FreeRTOS/pi32v2/portmacro.h", "void vPortYield(void);"),
    "mdelay": ("include_lib/system/os/os_api.h", "void mdelay(unsigned int ms);"),
    "msleep": ("include_lib/system/os/os_api.h", "void msleep(unsigned int ms);"),
    "udelay": ("include_lib/system/os/os_api.h", "void udelay(unsigned int t);"),
    "sys_timer_add": ("include_lib/system/timer.h", "u16 sys_timer_add(void *priv, void (*func)(void *priv), u32 msec);"),
    "sys_timer_add_to_task": ("include_lib/system/timer.h", "u16 sys_timer_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);"),
    "sys_timeout_add": ("include_lib/system/timer.h", "u16 sys_timeout_add(void *priv, void (*func)(void *priv), u32 msec);"),
    "sys_timeout_add_to_task": ("include_lib/system/timer.h", "u16 sys_timeout_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);"),
    "sys_timeout_del": ("include_lib/system/timer.h", "void sys_timeout_del(u16 id);"),
    "sys_timer_del": ("include_lib/system/timer.h", "void sys_timer_del(u16 id);"),
    "sys_timer_modify": ("include_lib/system/timer.h", "int sys_timer_modify(u16 id, u32 msec);"),
    "sys_timer_re_run": ("include_lib/system/timer.h", "void sys_timer_re_run(u16 id);"),
    "sys_timer_get_user_data": ("include_lib/system/timer.h", "void *sys_timer_get_user_data(u16 id);"),
    "sys_timer_set_user_data": ("include_lib/system/timer.h", "void sys_timer_set_user_data(u16 id, void *priv);"),
    "sys_timer_get_ms": ("include_lib/system/timer.h", "u32 sys_timer_get_ms(void);"),
    "sys_usec_timer_schedule": ("include_lib/system/timer.h", "void sys_usec_timer_schedule(struct sys_cpu_timer *);"),
    "usr_timer_add": ("include_lib/system/timer.h", "u16 usr_timer_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority);"),
    "usr_timeout_add": ("include_lib/system/timer.h", "u16 usr_timeout_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority);"),
    "usr_timer_del": ("include_lib/system/timer.h", "void usr_timer_del(u16 id);"),
    "usr_timeout_del": ("include_lib/system/timer.h", "void usr_timeout_del(u16 id);"),
    "usr_timer_schedule": ("include_lib/system/timer.h", "void usr_timer_schedule(void);"),
    "local_irq_disable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void local_irq_disable(void);"),
    "local_irq_enable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void local_irq_enable(void);"),
    "__local_irq_disable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void __local_irq_disable(void);"),
    "__local_irq_enable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void __local_irq_enable(void);"),
    "__local_irq_lock_cnt": ("include_lib/driver/cpu/wl82/asm/cpu.h", "int __local_irq_lock_cnt(void);"),
    "sys_local_irq_disable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void sys_local_irq_disable(void);"),
    "sys_local_irq_enable": ("include_lib/driver/cpu/wl82/asm/cpu.h", "void sys_local_irq_enable(void);"),
    "request_irq": ("include_lib/driver/cpu/wl82/asm/hwi.h", "void request_irq(unsigned char index, unsigned char priority, void (*handler)(void), unsigned char cpu_id);"),
    "unrequest_irq": ("include_lib/driver/cpu/wl82/asm/hwi.h", "void unrequest_irq(u8 index, u8 cpu_id);"),
    "bit_clr_ie": ("include_lib/driver/cpu/wl82/asm/hwi.h", "void bit_clr_ie(unsigned char index, u8 cpuid);"),
    "bit_set_ie": ("include_lib/driver/cpu/wl82/asm/hwi.h", "void bit_set_ie(unsigned char index, u8 cpuid);"),
    "irq_read": ("include_lib/driver/cpu/wl82/asm/hwi.h", "u8 irq_read(u32 index);"),
    "jiffies": ("include_lib/system/generic/jiffies.h", "extern volatile unsigned long jiffies;"),
    "jiffies_unit": ("system.a", "u32 jiffies_unit; // ms per jiffies tick (10 ms)"),
    "time_lapse": ("include_lib/system/sys_time.h", "unsigned int time_lapse(unsigned int *handle, unsigned int time_out);"),
    "sys_low_power_enable": ("system.a", "const int sys_low_power_enable;"),
}


def parse_nm_file(path: Path) -> dict[str, dict[str, set[str]]]:
    """Parse `nm` output grouped by archive member `.o`."""
    objs: dict[str, dict[str, set[str]]] = {}
    cur = "__root__"
    with path.open("r", encoding="utf-8", errors="replace") as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            if not line:
                continue
            if line.endswith(":"):
                cur = line[:-1]
                objs.setdefault(cur, {"D": set(), "U": set()})
                continue
            parts = line.split()
            if len(parts) == 2 and parts[0] == "U":
                objs.setdefault(cur, {"D": set(), "U": set()})["U"].add(parts[1])
            elif len(parts) >= 3:
                sym_type, sym = parts[1], parts[2]
                if sym_type == "U":
                    objs.setdefault(cur, {"D": set(), "U": set()})["U"].add(sym)
                elif sym_type not in ("N", "n"):
                    objs.setdefault(cur, {"D": set(), "U": set()})["D"].add(sym)
    return objs


def is_core_cpu_obj(obj_name: str) -> bool:
    return not any(obj_name.startswith(pfx) for pfx in CPU_EXCLUDED_OBJ_PREFIXES)


def scan_sdk_sources_for_symbols(symbols: set[str]) -> dict[str, list[str]]:
    """Find where unmatched symbols are defined in SDK C/H/LD files."""
    if not symbols:
        return {}
    search_dirs = [
        SDK_DIR / "apps" / "common" / "net" / "wifi_conf.c",
        SDK_DIR / "apps" / "common" / "config" / "log_config",
        SDK_DIR / "apps" / "common" / "system",
        SDK_DIR / "apps" / "wifi_story_machine" / "bt_ble",
        SDK_DIR / "cpu" / "wl82",
        SDK_DIR / "include_lib" / "system",
        SDK_DIR / "include_lib" / "driver" / "cpu" / "wl82",
        SDK_DIR / "include_lib" / "net",
        SDK_DIR / "include_lib" / "utils",
        SDK_DIR / "include_lib" / "btctrler",
        SDK_DIR / "include_lib" / "btstack",
    ]
    results: dict[str, list[str]] = defaultdict(list)
    files: list[Path] = []
    for p in search_dirs:
        if p.is_file():
            files.append(p)
        elif p.is_dir():
            for ext in ("*.c", "*.h", "*.ld"):
                files.extend(p.rglob(ext))

    sym_pattern = re.compile(r"\b(" + "|".join(re.escape(s) for s in sorted(symbols, key=len, reverse=True)) + r")\b")
    for fp in sorted(set(files)):
        try:
            text = fp.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        rel = str(fp.relative_to(SDK_DIR))
        for m in sym_pattern.finditer(text):
            sym = m.group(1)
            if rel not in results[sym] and len(results[sym]) < 4:
                results[sym].append(rel)
    return dict(results)


def categorize_symbol(sym: str, providers: list[str]) -> str:
    os_exact = {
        "os_current_task", "os_current_task_rom", "os_task_yield", "os_task_del_req",
        "os_task_del_res", "os_task_pend", "os_taskq_post_msg", "os_time_dly",
        "os_sem_create", "os_sem_del", "os_sem_pend", "os_sem_post", "os_sem_set",
        "os_sem_query", "os_sem_valid", "os_mutex_create", "os_mutex_del",
        "os_mutex_pend", "os_mutex_post", "os_mutex_valid",
        "thread_fork", "thread_kill", "thread_rpc", "task_create", "task_kill",
        "vPortYield", "mdelay", "msleep", "udelay", "jiffies", "jiffies_unit",
        "time_lapse", "sys_low_power_enable", "cpu1_run_flag",
    }
    if (
        sym in os_exact
        or sym.startswith(("os_", "sys_timer_", "sys_timeout_", "usr_timer_", "usr_timeout_", "sys_usec_timer_"))
        or "local_irq_" in sym
    ):
        return "os_kernel_osal"

    irq_linker_exact = {
        "request_irq", "unrequest_irq", "bit_clr_ie", "bit_set_ie", "irq_read",
        "cpu_in_irq", "cpu_irq_disabled",
        "exception_analyze", "isr_check_key", "main", "cpu1_main", "memory_init",
        "mkey_entry_addr", "mkey_dummy_func", "update_result_get",
        "nvram_jumpaddr_set", "nvram_signature_set", "maskrom_version",
        "bss_begin", "bss_size", "data_lma", "data_size", "data_vma",
        "FREE_DACHE_WAY", "FREE_IACHE_WAY",
        "norflash_write_cpu_unhold", "norflash_write_readback_check_en",
        "acl_rx_pool", "acl_rx_pool_end", "acl_tx_pool", "acl_tx_pool_end",
        "tws_bulk_pool", "tws_bulk_pool_end", "UPDATA_BREDR_BASE_BEG", "__BT_UPDATA_JUMP",
        "spi_cache_way_switch", "bt_sfr_pop",
    }
    if (
        sym in irq_linker_exact
        or sym.startswith(("_ram0_", "_SPI_CODE_", "cache_ram_", "_reboot_"))
        or sym.endswith(("_begin", "_end"))
    ):
        return "irq_exception_linker"

    mem_libc_exact = {
        "malloc", "free", "zalloc", "calloc", "realloc",
        "ram_malloc", "ram_free", "vmalloc", "kfree", "kzalloc",
        "xPortGetPhysiceMemorySize",
        "abort", "errno", "__ctype_ptr__", "__assert_func",
        "cpu_assert_debug", "ASCII_StrCmp", "ASCII_IntToStr", "ASCII_StrToInt",
        "simple_strtol", "sscanf", "strdup", "qsort", "rand", "atoi", "strtoul", "strtol",
        "localtime_r", "mktime", "local_time_init_flag", "ceil", "sys_memcpy_swap",
        "cbuf_read_alloc", "cbuf_read_updata", "cbuf_write_alloc", "cbuf_write_updata",
        "cbuf_clear", "cbuf_get_data_size", "cbuf_init", "cbuf_read", "cbuf_write",
        "lbuf_avaliable", "lbuf_free_check", "lbuf_inc_ref", "lbuf_real_size",
    }
    if sym in mem_libc_exact or sym.startswith(("str", "mem", "is", "lbuf_", "cbuf_")) or "libc" in providers or "libm" in providers:
        return "memory_libc_runtime"

    if sym in {"config_asser", "const_eq_debug", "EQ_PRIV_SECTION_NUM"}:
        return "logging_misc"

    if (
        sym.startswith(("lwip_", "dhcps_", "mbedtls_", "if_"))
        or sym in {"Init_LwIP", "Unint_LwIP", "hmac_sha256", "bt_ethernetif_input"}
    ):
        return "net_lwip_tls"

    wireless_cfg_exact = {
        "syscfg_read", "syscfg_write", "bt_vm_interface", "sdfile_get_disk_capacity",
        "adc_add_sample_ch", "adc_get_value", "adc_get_voltage",
        "AsicRxAntEvalTimeout", "BeaconUpdateExec", "GET_WL_STA_DAT",
        "wl_ap_init", "wl_rfd_ram_lut", "usb_pll_init", "rtc_init_data",
        "ext_sdio_host_mutex_pend", "ext_sdio_host_mutex_post",
        "ext_sdio_irq_sem_post", "ext_sdio_sem_pend", "ext_sdio_sem_post",
        "mmc_cmd_check", "gpcnt_data",
        "ESCO_FORWARD_ENABLE", "LOOP_OVERTAKE", "a2dp_mutual_support", "adt_profile_support",
        "bb_ic_package_limit", "bb_le_clk_get_time_us", "ble_disable_wait_enable",
        "btagc_enalbe", "channel_packet_clear", "dut_hci_emit_le_meta_event",
        "handle_scan_callback", "hid_conn_depend_on_dev_company",
        "le_bb_pis_heartbeat_pkt_en", "lctrBisCalcMaxPduTimeUsec", "lctrPhysBitToPhy",
        "lmp_ch_update_resume_hdl", "mesh_hci_event_callback",
        "rf_mdm_con_ble_sync_word", "rx_fre_offset_adjust_enable",
        "sbc_cal_energy", "sdk_version_info_get",
    }
    if (
        sym in wireless_cfg_exact
        or sym.startswith((
            "WIFI_", "WL_", "DSSS_", "DS_", "STF_", "MAX_", "wifi_", "wfdet_",
            "set_bss_", "get_bss_", "get_stored_", "set_scan_",
            "CONFIG_", "config_", "bt_", "btstack_", "bredr_", "hci_", "ll_", "tws_", "sniff_", "more_",
        ))
        or sym in {"RFIinitUseTrimValue", "RTDebugLevel", "RxReorderEnable"}
    ):
        return "wireless_bt_board_nvm"

    return "logging_misc"


def run_docker_dump() -> None:
    DUMP_DIR.mkdir(parents=True, exist_ok=True)
    archives = [f"cpu/wl82/liba/{n}.a" for n in RETAINED_LIBS] + ["cpu/wl82/liba/wl_wifi.a"]
    for ref in REFERENCE_LIBS:
        if ref in ("libc", "libm", "libcompiler_rt"):
            archives.append(f"include_lib/newlib/pi32v2-lib/{ref}.a")
        else:
            archives.append(f"cpu/wl82/liba/{ref}.a")

    script = "; ".join(
        f"/opt/jieli/pi32v2/bin/nm --plugin /opt/jieli/common/bin/LLVMgold.so "
        f'"third_party/fw-AC79_AIoT_SDK/{a}" > "build/nm_dumps/{Path(a).stem}.nm" 2>"build/nm_dumps/{Path(a).stem}.err"'
        for a in archives
    )
    cmd = [
        "docker", "run", "--rm", "--platform", "linux/amd64",
        "-v", f"{REPO_ROOT}:/work", "-w", "/work",
        "jieli-pi32v2", "sh", "-c", script,
    ]
    subprocess.run(cmd, check=True)


def audit() -> dict:
    libs_objs: dict[str, dict[str, dict[str, set[str]]]] = {}
    for nm_file in sorted(DUMP_DIR.glob("*.nm")):
        libs_objs[nm_file.stem] = parse_nm_file(nm_file)

    missing = [n for n in RETAINED_LIBS if n not in libs_objs]
    if missing:
        raise FileNotFoundError(f"Missing .nm dumps for retained libs: {missing}")

    # Build provider lookup across reference libs
    ref_defs: dict[str, set[str]] = {}
    for ref in REFERENCE_LIBS:
        if ref in libs_objs:
            ref_defs[ref] = set().union(*(o["D"] for o in libs_objs[ref].values()))

    # Analyze Primary Active Set: wl_rf_common, wl_wifi_sta, wpasupplicant, hsm + core cpu.a objs
    per_lib_stats = {}
    combined_def: set[str] = set()
    sym_requirers: dict[str, set[str]] = defaultdict(set)
    sym_cpu_objs: dict[str, set[str]] = defaultdict(set)

    for name in RETAINED_LIBS:
        objs = libs_objs[name]
        kept_objs = {
            o: s for o, s in objs.items()
            if (name != "cpu" or is_core_cpu_obj(o))
        }
        lib_d = set().union(*(s["D"] for s in kept_objs.values()))
        lib_u = set().union(*(s["U"] for s in kept_objs.values()))
        lib_self_u = lib_u - lib_d
        combined_def |= lib_d

        for o, s in kept_objs.items():
            for u in s["U"]:
                if u not in lib_d:
                    sym_requirers[u].add(name)
                    if name == "cpu":
                        sym_cpu_objs[u].add(o)

        lib_path = MIN_DIR / "lib" / f"{name}.a"
        per_lib_stats[name] = {
            "bytes": lib_path.stat().st_size if lib_path.is_file() else 0,
            "total_objects": len(objs),
            "audited_objects": len(kept_objs),
            "excluded_objects": len(objs) - len(kept_objs),
            "defined_symbols": len(lib_d),
            "self_unresolved_symbols": len(lib_self_u),
        }

    unresolved = sorted(s for s in sym_requirers if s not in combined_def)
    src_hits = scan_sdk_sources_for_symbols(set(unresolved))

    categorized: dict[str, list[dict]] = defaultdict(list)
    for sym in unresolved:
        providers = sorted(ref for ref, defs in ref_defs.items() if sym in defs)
        cat = categorize_symbol(sym, providers)
        entry = {
            "symbol": sym,
            "required_by_libs": sorted(sym_requirers[sym]),
            "required_by_cpu_objs": sorted(sym_cpu_objs[sym]),
            "sdk_archive_providers": providers,
            "sdk_source_refs": src_hits.get(sym, []),
        }
        if sym in OSAL_NOTES:
            entry["header"] = OSAL_NOTES[sym][0]
            entry["prototype"] = OSAL_NOTES[sym][1]
        categorized[cat].append(entry)

    # Full-archive cpu.a unresolved (including video/camera/LCD/USB) for comparison
    full_cpu_d = set().union(*(s["D"] for s in libs_objs["cpu"].values()))
    full_cpu_u = set().union(*(s["U"] for s in libs_objs["cpu"].values()))
    full_combined_d = combined_def | full_cpu_d
    full_combined_u = set(sym_requirers.keys()) | (full_cpu_u - full_cpu_d)
    full_unresolved_count = len(full_combined_u - full_combined_d)

    # wl_wifi.a vs wl_wifi_sta.a delta
    sta_d = set().union(*(s["D"] for s in libs_objs["wl_wifi_sta"].values()))
    sta_u = set().union(*(s["U"] for s in libs_objs["wl_wifi_sta"].values())) - sta_d
    ap_d = set().union(*(s["D"] for s in libs_objs["wl_wifi"].values()))
    ap_u = set().union(*(s["U"] for s in libs_objs["wl_wifi"].values())) - ap_d

    # audio_server.a summary
    aud_d = set().union(*(s["D"] for s in libs_objs["audio_server"].values()))
    aud_u = set().union(*(s["U"] for s in libs_objs["audio_server"].values())) - aud_d

    # Compute baseline (Wi-Fi + Audio only) vs BT-included delta
    base_d: set[str] = set()
    base_u: set[str] = set()
    for bname in BASELINE_WIFI_AUDIO_LIBS:
        bobjs = {o: s for o, s in libs_objs[bname].items() if (bname != "cpu" or is_core_cpu_obj(o))}
        bd = set().union(*(s["D"] for s in bobjs.values()))
        bu = set().union(*(s["U"] for s in bobjs.values())) - bd
        base_d |= bd
        base_u |= bu
    base_unresolved = base_u - base_d
    bt_added_unresolved = sorted(set(unresolved) - base_unresolved)
    bt_added_osal = [s for s in bt_added_unresolved if categorize_symbol(s, sorted(ref for ref, defs in ref_defs.items() if s in defs)) == "os_kernel_osal"]

    report = {
        "primary_active_set": {
            "retained_libs": list(RETAINED_LIBS),
            "cpu_excluded_object_prefixes": list(CPU_EXCLUDED_OBJ_PREFIXES),
            "per_lib_stats": per_lib_stats,
            "total_defined_symbols": len(combined_def),
            "total_unresolved_symbols": len(unresolved),
            "category_counts": {k: len(v) for k, v in sorted(categorized.items())},
            "categories": {k: sorted(v, key=lambda x: x["symbol"]) for k, v in sorted(categorized.items())},
        },
        "comparisons": {
            "bt_delta": {
                "baseline_wifi_audio_unresolved_count": len(base_unresolved),
                "with_bt_unresolved_count": len(unresolved),
                "added_unresolved_total": len(bt_added_unresolved),
                "added_osal_count": len(bt_added_osal),
                "added_osal_symbols": bt_added_osal,
                "added_all_symbols": bt_added_unresolved,
            },
            "full_cpu_plus_wifi_bt_unresolved_count": full_unresolved_count,
            "wl_wifi_vs_wl_wifi_sta": {
                "wl_wifi_sta_objs": len(libs_objs["wl_wifi_sta"]),
                "wl_wifi_objs": len(libs_objs["wl_wifi"]),
                "extra_undefs_in_wl_wifi": sorted(ap_u - sta_u),
                "extra_undefs_in_wl_wifi_sta": sorted(sta_u - ap_u),
            },
            "audio_server_summary": {
                "objects": len(libs_objs["audio_server"]),
                "defined_symbols": len(aud_d),
                "self_unresolved_symbols": len(aud_u),
                "note": "Excluded from minimal set; low-level DAC (dac.c.o) and Mic ADC (adc.c.o) reside in cpu.a.",
            },
        },
    }

    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n")
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dump", action="store_true", help="Re-run Docker nm dump before auditing")
    args = parser.parse_args()

    if args.dump:
        run_docker_dump()

    report = audit()
    p = report["primary_active_set"]
    print(f"Audited libs: {', '.join(p['retained_libs'])}")
    print(f"Total defined: {p['total_defined_symbols']}, Total unresolved: {p['total_unresolved_symbols']}")
    print("Category breakdown:")
    for k, cnt in p["category_counts"].items():
        print(f"  {k}: {cnt}")
    print(f"Wrote {OUT_JSON.relative_to(REPO_ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
