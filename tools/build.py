#!/usr/bin/env python3
"""Cross-platform pure-Python LLVM 23 build driver for platform-ac79 (macOS / Linux / Windows).

Reads board parameters from platform/ac79/boards/<board>.json and uses the upstream
pi32v2-llvm release package via tools/toolchain.py.
Runnable standalone:
  python3 tools/build.py [--board xiaodu_pcb] [--clean] [--pack] [--flash] [-j N]
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import glob
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import time


REPO_ROOT = Path(__file__).resolve().parent.parent

LIB_WIFI = (
    "third_party/ac79_min/lib/wl_wifi.a",
    "third_party/ac79_min/lib/wl_rf_common.a",
    "third_party/ac79_min/lib/wpasupplicant.a",
    "third_party/ac79_min/lib/hsm.a",
)
LIB_BT = (
    "third_party/ac79_min/lib/btctrler.a",
)

MBEDTLS_SRCS = (
    "net/mbedtls/library/aes.c",
    "net/mbedtls/library/asn1parse.c",
    "net/mbedtls/library/asn1write.c",
    "net/mbedtls/library/base64.c",
    "net/mbedtls/library/bignum.c",
    "net/mbedtls/library/chacha20.c",
    "net/mbedtls/library/chachapoly.c",
    "net/mbedtls/library/cipher.c",
    "net/mbedtls/library/cipher_wrap.c",
    "net/mbedtls/library/constant_time.c",
    "net/mbedtls/library/ctr_drbg.c",
    "net/mbedtls/library/ecdh.c",
    "net/mbedtls/library/ecdsa.c",
    "net/mbedtls/library/ecp.c",
    "net/mbedtls/library/ecp_curves.c",
    "net/mbedtls/library/entropy.c",
    "net/mbedtls/library/entropy_poll.c",
    "net/mbedtls/library/error.c",
    "net/mbedtls/library/gcm.c",
    "net/mbedtls/library/md.c",
    "net/mbedtls/library/oid.c",
    "net/mbedtls/library/pem.c",
    "net/mbedtls/library/pk.c",
    "net/mbedtls/library/pk_wrap.c",
    "net/mbedtls/library/pkparse.c",
    "net/mbedtls/library/platform.c",
    "net/mbedtls/library/platform_util.c",
    "net/mbedtls/library/poly1305.c",
    "net/mbedtls/library/rsa.c",
    "net/mbedtls/library/rsa_internal.c",
    "net/mbedtls/library/sha1.c",
    "net/mbedtls/library/sha256.c",
    "net/mbedtls/library/sha512.c",
    "net/mbedtls/library/ssl_ciphersuites.c",
    "net/mbedtls/library/ssl_cli.c",
    "net/mbedtls/library/ssl_msg.c",
    "net/mbedtls/library/ssl_tls.c",
    "net/mbedtls/library/x509.c",
    "net/mbedtls/library/x509_crt.c",
)

CORE_C_SRCS = (
    "board/board.c",
    "board/audio_codec.c",
    "board/norflash_nvs.c",
    "board/usb_cdc.c",
    "os/freertos/list.c",
    "os/freertos/queue.c",
    "os/freertos/tasks.c",
    "os/freertos/timers.c",
    "os/freertos/event_groups.c",
    "os/freertos/heap_4.c",
    "os/port/pi32v2/irq.c",
    "os/port/pi32v2/port.c",
    "os/osal/osal_core.c",
    "os/osal/osal_timer.c",
    "os/osal/osal_mem.c",
    "net/lwip/src/netif/ethernet.c",
    "net/lwip_port/sys_arch.c",
    "net/lwip_port/wifi_netif.c",
    "net/lwip_port/dhcps.c",
    "net/wifi_glue.c",
    "net/wifi_crypto.c",
    "net/mbedtls_port/mbedtls_port.c",
    "bt/bt_lbuf.c",
    "bt/bt_glue.c",
    "fs/littlefs/lfs.c",
    "fs/littlefs/lfs_util.c",
)

CORE_CXX_SRCS = (
    "core/cpp_runtime.cpp",
    "core/arduino_main.cpp",
    "core/WString.cpp",
    "core/Print.cpp",
    "core/Stream.cpp",
    "core/IPAddress.cpp",
    "core/Preferences.cpp",
    "core/Serial.cpp",
    "core/HardwareSerial.cpp",
    "core/Wire.cpp",
    "core/SPI.cpp",
    "core/LittleFS.cpp",
    "core/BLE.cpp",
    "core/WiFi.cpp",
    "core/WiFiClientSecure.cpp",
    "core/HTTPClient.cpp",
    "core/WebServer.cpp",
    "core/SNTP.cpp",
    "core/Audio.cpp",
    "core/Mic.cpp",
    "core/Button.cpp",
)

ASM_SRCS = (
    "board/startup.S",
    "os/port/pi32v2/port_asm.S",
)

BASE_INCLUDES = (
    "os/freertos",
    "os/freertos/include",
    "os/port/pi32v2",
    "os/osal",
    "board",
    "bt",
    "core",
    "lib/ac79-websocket/src",
    "lib/ac79-opus/src",
    "lib/ac79-wifimanager/src",
    "lib/ac79-aec/src",
    "lib/ac79-kws/src",
    "net/lwip/src/include",
    "net/lwip_port",
    "net/mbedtls/include",
    "net/mbedtls_port",
    "audio/opus/include",
    "fs/littlefs",
)


def _exe(path: Path) -> str:
    if os.name == "nt" and path.suffix.lower() != ".exe":
        return str(path.with_suffix(".exe"))
    return str(path)


def _load_board_config(project_dir: Path, board_name: str) -> dict:
    board_path = project_dir / "platform" / "ac79" / "boards" / f"{board_name}.json"
    if not board_path.is_file():
        raise FileNotFoundError(f"Board definition not found: {board_path}")
    with open(board_path, "r", encoding="utf-8") as fh:
        return json.load(fh)


def _glob_rel(project_dir: Path, pattern: str) -> list[str]:
    matches = glob.glob(str(project_dir / pattern))
    return sorted(os.path.relpath(m, project_dir).replace("\\", "/") for m in matches if os.path.isfile(m))


def _dedup_sorted(items: list[str]) -> list[str]:
    return sorted({x.replace("\\", "/") for x in items if x})


def _parse_depfile(dep_path: Path) -> list[str]:
    try:
        lines = dep_path.read_text(encoding="utf-8", errors="ignore").splitlines()
    except OSError:
        return []
    rule_parts: list[str] = []
    for line in lines:
        stripped = line.rstrip()
        if not stripped:
            if rule_parts:
                break
            continue
        if stripped.endswith("\\"):
            rule_parts.append(stripped[:-1])
        else:
            rule_parts.append(stripped)
            break
    text = " ".join(rule_parts)
    m = re.search(r":\s+", text)
    if not m:
        return []
    deps_part = text[m.end():]
    tokens = []
    cur = []
    i = 0
    n = len(deps_part)
    while i < n:
        ch = deps_part[i]
        if ch == "\\" and i + 1 < n and deps_part[i + 1] == " ":
            cur.append(" ")
            i += 2
        elif ch.isspace():
            if cur:
                tokens.append("".join(cur))
                cur = []
            i += 1
        else:
            cur.append(ch)
            i += 1
    if cur:
        tokens.append("".join(cur))
    return tokens


def _needs_rebuild(project_dir: Path, src_rel: str, obj_path: Path, dep_path: Path | None) -> bool:
    if not obj_path.is_file():
        return True
    obj_mtime = obj_path.stat().st_mtime
    src_path = project_dir / src_rel
    if src_path.stat().st_mtime > obj_mtime:
        return True
    if dep_path is not None:
        if not dep_path.is_file():
            return True
        for dep in _parse_depfile(dep_path):
            p = Path(dep)
            if not p.is_absolute():
                p = project_dir / p
            if not p.is_file() or p.stat().st_mtime > obj_mtime:
                return True
    return False


def _discover_arduinojson_inc(project_dir: Path, extra_includes: list[str]) -> str | None:
    for inc in extra_includes:
        p = Path(inc)
        if not p.is_absolute():
            p = project_dir / p
        if (p / "ArduinoJson.h").is_file():
            return None
    env_inc = os.environ.get("ARDUINOJSON_INC", "").strip()
    if env_inc:
        p = Path(env_inc)
        if not p.is_absolute():
            p = project_dir / p
        if (p / "ArduinoJson.h").is_file():
            return os.path.relpath(p, project_dir).replace("\\", "/")
    for cand in sorted(glob.glob(str(project_dir / ".pio" / "libdeps" / "*" / "ArduinoJson" / "src"))):
        if os.path.isfile(os.path.join(cand, "ArduinoJson.h")):
            return os.path.relpath(cand, project_dir).replace("\\", "/")
    return None


def build_llvm23(
    project_dir: Path | str = REPO_ROOT,
    board_name: str = "xiaodu_pcb",
    llvm23_dir: str = "",
    newlib_dir: str = "",
    build_dir: str = "build-llvm23",
    extra_cflags: list[str] | None = None,
    extra_includes: list[str] | None = None,
    extra_c_srcs: list[str] | None = None,
    extra_cxx_srcs: list[str] | None = None,
    jobs: int | None = None,
    clean: bool = False,
    pack: bool = False,
    base_flash: str = "",
    boot_bin: str = "",
    verbose: bool = False,
) -> tuple[Path, dict]:
    project_dir = Path(project_dir).resolve()
    tools_dir = str(project_dir / "tools")
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import chip_config as ac79_chip_config  # pylint: disable=import-outside-toplevel
    import toolchain as ac79_toolchain  # pylint: disable=import-outside-toplevel

    board_cfg = _load_board_config(project_dir, board_name)
    build_cfg = board_cfg.get("build", {})
    chip_name = str(build_cfg.get("chip", "")).strip()
    chip_profile = ac79_chip_config.load_chip_profile(project_dir, chip_name) if chip_name else {}
    chip_def_flags = [
        f"-D{name}={val}" for name, val in (ac79_chip_config.chip_cpp_defines(chip_profile) if chip_profile else [])
    ]
    mcpu = str(build_cfg.get("mcpu", chip_profile.get("mcpu", "r3"))).strip()
    f_cpu = str(build_cfg.get("f_cpu", chip_profile.get("f_cpu", "320000000L"))).strip()
    sdram_size = int(build_cfg.get("sdram_size", chip_profile.get("sdram_size", 2097152)))
    variant = str(build_cfg.get("variant", board_name)).strip()
    board_src = str(build_cfg.get("board_src", "")).strip()
    ldscript_rel = str(build_cfg.get("ldscript", "board/bank2_xip.ld")).strip()
    xip_base = str(build_cfg.get("xip_base", "0x02000120")).strip()
    chip_key = str(build_cfg.get("chip_key", "0x14fa")).strip()

    out_dir = Path(build_dir)
    if not out_dir.is_absolute():
        out_dir = project_dir / out_dir

    if clean and out_dir.exists():
        print(f"[ac79] Cleaning {out_dir}")
        shutil.rmtree(out_dir, ignore_errors=True)

    llvm_root = ac79_toolchain.resolve_toolchain(
        explicit_dir=llvm23_dir,
        project_dir=project_dir,
        auto_download=True,
    )

    newlib_root_str = newlib_dir or os.environ.get("NEWLIB_DIR", "").strip() or "third_party/ac79_min/newlib"
    newlib_root = Path(newlib_root_str)
    if not newlib_root.is_absolute():
        newlib_root = (project_dir / newlib_root).resolve()

    cc = _exe(llvm_root / "bin" / "clang")
    ld = _exe(llvm_root / "bin" / "ld.lld")
    objdump = _exe(llvm_root / "bin" / "llvm-objdump")
    compiler_rt = ac79_toolchain.find_compiler_rt(llvm_root)
    lib_c = newlib_root / "pi32v2-lib" / "libc.a"
    lib_m = newlib_root / "pi32v2-lib" / "libm.a"

    for req_path, label in (
        (Path(cc), "LLVM 23 clang"),
        (Path(ld), "LLVM 23 ld.lld"),
        (compiler_rt, "LLVM 23 compiler-rt"),
        (lib_c, "newlib libc.a (run python3 tools/extract_sdk.py first)"),
        (lib_m, "newlib libm.a (run python3 tools/extract_sdk.py first)"),
    ):
        if not req_path.is_file():
            raise FileNotFoundError(f"Missing {label}: {req_path}")

    for lib_rel in (*LIB_WIFI, *LIB_BT):
        if not (project_dir / lib_rel).is_file():
            raise FileNotFoundError(
                f"Missing required archive {lib_rel} (run python3 tools/extract_sdk.py first)"
            )

    extra_cflags = list(extra_cflags or [])
    extra_includes = [inc.replace("\\", "/") for inc in (extra_includes or [])]
    extra_c_srcs = list(extra_c_srcs or [])
    extra_cxx_srcs = list(extra_cxx_srcs or [])

    sys_inc_flags = [f"-I{os.path.relpath(newlib_root / 'include', project_dir)}"]
    auto_json = _discover_arduinojson_inc(project_dir, extra_includes)
    if auto_json:
        sys_inc_flags.append(f"-I{auto_json}")

    variant_inc = f"platform/ac79/variants/{variant}"
    base_inc_list = list(BASE_INCLUDES) + [variant_inc]
    seen_inc = set(base_inc_list)
    inc_flags = list(sys_inc_flags) + [f"-I{d}" for d in base_inc_list]
    for d in extra_includes:
        if d not in seen_inc:
            seen_inc.add(d)
            inc_flags.append(f"-I{d}")

    cflags = [
        "-target", "pi32v2", f"-mcpu={mcpu}", "-Oz", "-g", "-fno-common", "-integrated-as",
        "-ffunction-sections", "-fdata-sections", "-ffreestanding", "-fno-builtin",
        "-DARDUINO=100", f"-DF_CPU={f_cpu}", '-DMBEDTLS_CONFIG_FILE="mbedtls_config.h"',
        "-DLFS_NO_DEBUG", "-DLFS_NO_WARN", "-DLFS_NO_ERROR", "-DLFS_NO_ASSERT",
        *chip_def_flags,
        "-Wall", "-Werror=implicit-function-declaration", "-Werror=return-type",
        *inc_flags, *extra_cflags,
    ]

    opus_cflags = [
        "-target", "pi32v2", f"-mcpu={mcpu}", "-Oz", "-g", "-fno-common", "-integrated-as",
        "-ffunction-sections", "-fdata-sections", "-ffreestanding", "-fno-builtin",
        "-DHAVE_CONFIG_H", "-DOPUS_BUILD", "-DFIXED_POINT", "-DDISABLE_FLOAT_API", "-DVAR_ARRAYS",
        "-Wno-unused-variable", "-Wno-unused-function", "-Wno-sign-compare", "-Wno-shift-negative-value",
        f"-I{os.path.relpath(newlib_root / 'include', project_dir)}",
        "-Iaudio/opus_port",
        "-Iaudio/opus/include",
        "-Iaudio/opus/celt",
        "-Iaudio/opus/silk",
        "-Iaudio/opus/silk/fixed",
    ]

    cxxflags = [
        "-target", "pi32v2", f"-mcpu={mcpu}", "-Oz", "-g", "-fno-common", "-integrated-as",
        "-ffunction-sections", "-fdata-sections", "-x", "c++", "-std=c++14",
        "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics",
        "-ffreestanding", "-fno-builtin",
        "-DARDUINO=100", f"-DF_CPU={f_cpu}", '-DMBEDTLS_CONFIG_FILE="mbedtls_config.h"',
        "-DLFS_NO_DEBUG", "-DLFS_NO_WARN", "-DLFS_NO_ERROR", "-DLFS_NO_ASSERT",
        *chip_def_flags,
        "-Wall", "-Werror=return-type",
        "-Icore/cxx_compat", *inc_flags, *extra_cflags,
    ]

    asflags = ["-target", "pi32v2", f"-mcpu={mcpu}", "-g", "-integrated-as"]

    lwip_srcs = (
        _glob_rel(project_dir, "net/lwip/src/core/*.c")
        + _glob_rel(project_dir, "net/lwip/src/core/ipv4/*.c")
        + _glob_rel(project_dir, "net/lwip/src/api/*.c")
    )
    board_c_srcs = [f"board/{board_src}"] if board_src else []
    c_srcs = _dedup_sorted(list(CORE_C_SRCS) + board_c_srcs + lwip_srcs + list(MBEDTLS_SRCS) + extra_c_srcs)
    opus_srcs = _dedup_sorted(
        _glob_rel(project_dir, "audio/opus/src/*.c")
        + _glob_rel(project_dir, "audio/opus/celt/*.c")
        + _glob_rel(project_dir, "audio/opus/silk/*.c")
        + _glob_rel(project_dir, "audio/opus/silk/fixed/*.c")
    )
    cxx_srcs = _dedup_sorted(
        list(CORE_CXX_SRCS)
        + _glob_rel(project_dir, "lib/*/src/*.cpp")
        + _glob_rel(project_dir, "src/*.cpp")
        + extra_cxx_srcs
    )
    s_srcs = list(ASM_SRCS)

    obj_root = out_dir / "obj"
    tasks: list[tuple[str, Path, list[str]]] = []

    def obj_for(rel_src: str) -> Path:
        return obj_root / Path(rel_src).with_suffix(".o")

    s_objs: list[Path] = []
    for src in s_srcs:
        obj = obj_for(src)
        s_objs.append(obj)
        if _needs_rebuild(project_dir, src, obj, None):
            tasks.append((src, obj, [cc, *asflags, "-c", src, "-o", str(obj)]))

    c_objs: list[Path] = []
    for src in c_srcs:
        obj = obj_for(src)
        c_objs.append(obj)
        dep = obj.with_suffix(".d")
        if _needs_rebuild(project_dir, src, obj, dep):
            tasks.append((src, obj, [cc, *cflags, "-MMD", "-MP", "-c", src, "-o", str(obj)]))

    opus_objs: list[Path] = []
    for src in opus_srcs:
        obj = obj_for(src)
        opus_objs.append(obj)
        dep = obj.with_suffix(".d")
        if _needs_rebuild(project_dir, src, obj, dep):
            tasks.append((src, obj, [cc, *opus_cflags, "-MMD", "-MP", "-c", src, "-o", str(obj)]))

    cxx_objs: list[Path] = []
    for src in cxx_srcs:
        obj = obj_for(src)
        cxx_objs.append(obj)
        dep = obj.with_suffix(".d")
        if _needs_rebuild(project_dir, src, obj, dep):
            tasks.append((src, obj, [cc, *cxxflags, "-MMD", "-MP", "-c", src, "-o", str(obj)]))

    t0 = time.monotonic()
    max_workers = jobs or max(1, os.cpu_count() or 4)
    if tasks:
        print(f"[ac79] Compiling {len(tasks)} file(s) with {max_workers} worker(s)...")

        def run_one(item: tuple[str, Path, list[str]]) -> tuple[str, int, str, str]:
            src_rel, obj_path, cmd = item
            obj_path.parent.mkdir(parents=True, exist_ok=True)
            if verbose:
                print(" ".join(cmd))
            res = subprocess.run(cmd, cwd=project_dir, capture_output=True, text=True)
            return src_rel, res.returncode, res.stdout, res.stderr

        failed = False
        with ThreadPoolExecutor(max_workers=max_workers) as pool:
            futures = [pool.submit(run_one, item) for item in tasks]
            for fut in as_completed(futures):
                src_rel, rc, out, err = fut.result()
                if out:
                    sys.stdout.write(out)
                if err:
                    sys.stderr.write(err)
                if rc != 0:
                    sys.stderr.write(f"[ac79] Compile failed: {src_rel}\n")
                    failed = True
        if failed:
            raise RuntimeError("Compilation failed")

    all_objs = s_objs + c_objs + opus_objs + cxx_objs
    app_elf = out_dir / "app.elf"
    app_map = out_dir / "app.map"
    app_bin = out_dir / "app.bin"
    ld_script = Path(ldscript_rel) if os.path.isabs(ldscript_rel) else (project_dir / ldscript_rel)

    link_inputs = [
        *all_objs,
        *(project_dir / p for p in (*LIB_WIFI, *LIB_BT)),
        lib_c,
        lib_m,
        compiler_rt,
        ld_script,
    ]
    need_link = (not app_elf.is_file()) or any(p.stat().st_mtime > app_elf.stat().st_mtime for p in link_inputs)

    if need_link:
        out_dir.mkdir(parents=True, exist_ok=True)
        rel_objs = [os.path.relpath(p, project_dir).replace("\\", "/") for p in all_objs]
        ld_cmd = [
            ld,
            "-o", os.path.relpath(app_elf, project_dir),
            "--start-group",
            *rel_objs,
            *LIB_WIFI,
            *LIB_BT,
            "--end-group",
            os.path.relpath(lib_c, project_dir),
            os.path.relpath(lib_m, project_dir),
            str(compiler_rt),
            f"--plugin-opt=mcpu={mcpu}",
            "-mllvm=-pi32v2-large-program",
            "--gc-sections",
            f"--defsym=__AC79_SDRAM_SIZE={sdram_size}",
            "-T", str(ld_script),
            f"-Map={os.path.relpath(app_map, project_dir)}",
        ]
        print(f"[ac79] Linking {os.path.relpath(app_elf, project_dir)}...")
        res = subprocess.run(ld_cmd, cwd=project_dir)
        if res.returncode != 0:
            raise RuntimeError("Linking failed")

    if need_link or not app_bin.is_file() or app_elf.stat().st_mtime > app_bin.stat().st_mtime:
        res = subprocess.run(
            [
                sys.executable,
                str(project_dir / "tools" / "elf2bin.py"),
                str(app_elf),
                str(app_bin),
                "--base", xip_base,
            ],
            cwd=project_dir,
        )
        if res.returncode != 0:
            raise RuntimeError("elf2bin failed")
        print(
            f"[ac79] Built {os.path.relpath(app_bin, project_dir)} "
            f"({app_bin.stat().st_size} B) in {time.monotonic() - t0:.2f}s"
        )
        if Path(objdump).is_file():
            sec = subprocess.run([objdump, "-h", str(app_elf)], cwd=project_dir, capture_output=True, text=True)
            for line in sec.stdout.splitlines():
                if any(tok in line for tok in (".text", ".rodata", ".ram_code", ".data", ".bss")):
                    print(line)

    if pack:
        bank2_bin = out_dir / "app_bank2.bin"
        emu_8m_bin = out_dir / "emu_8m.bin"
        pack_cmd = [
            sys.executable,
            str(project_dir / "tools" / "pack_app.py"),
            "--app", str(app_bin),
            "--out", str(bank2_bin),
        ]
        b_flash = base_flash or os.environ.get("AC79_BASE_FLASH", "").strip()
        b_boot = boot_bin or os.environ.get("BOOT_BIN", "").strip()
        if b_flash and os.path.isfile(b_flash) and os.access(b_flash, os.R_OK):
            pack_cmd.extend(["--base-flash", b_flash, "--emu-out", str(emu_8m_bin)])
            if b_boot and os.path.isfile(b_boot) and os.access(b_boot, os.R_OK):
                pack_cmd.extend(["--uboot", b_boot])
        else:
            pack_cmd.extend(["--chip-key", chip_key])
        res = subprocess.run(pack_cmd, cwd=project_dir)
        if res.returncode != 0:
            raise RuntimeError("pack_app failed")
        return bank2_bin, board_cfg

    return app_bin, board_cfg


def main() -> int:
    ap = argparse.ArgumentParser(description="Cross-platform LLVM 23 build driver for platform-ac79")
    ap.add_argument("--board", default="xiaodu_pcb", help="Board name in platform/ac79/boards/<board>.json")
    ap.add_argument("--llvm23-dir", default="", help="Optional local pi32v2-llvm release directory override")
    ap.add_argument("--build-dir", default="build-llvm23", help="Output build directory")
    ap.add_argument("--clean", action="store_true", help="Clean build directory before building")
    ap.add_argument("--pack", action="store_true", help="Pack Bank 2 JLFS image (app_bank2.bin)")
    ap.add_argument("--flash", action="store_true", help="Pack and flash Bank 2 via tools/cdc_flash.py")
    ap.add_argument("--port", default="", help="Optional serial port for --flash")
    ap.add_argument("-j", "--jobs", type=int, default=0, help="Parallel compile jobs (default: CPU count)")
    ap.add_argument("--extra-cflags", default="", help="Extra compiler flags")
    ap.add_argument("-v", "--verbose", action="store_true", help="Print full compiler commands")
    args = ap.parse_args()

    extra_flags = shlex.split(args.extra_cflags) if args.extra_cflags else []
    env_extra = os.environ.get("EXTRA_CFLAGS", "").strip()
    if env_extra:
        extra_flags.extend(shlex.split(env_extra))

    out_path, board_cfg = build_llvm23(
        project_dir=REPO_ROOT,
        board_name=args.board,
        llvm23_dir=args.llvm23_dir,
        build_dir=args.build_dir,
        extra_cflags=extra_flags,
        jobs=args.jobs or None,
        clean=args.clean,
        pack=args.pack or args.flash,
        verbose=args.verbose,
    )

    if args.flash:
        offset = str(board_cfg.get("upload", {}).get("offset_address", "0x346000")).strip()
        flash_cmd = [sys.executable, str(REPO_ROOT / "tools" / "cdc_flash.py")]
        if args.port:
            flash_cmd.extend(["--port", args.port])
        flash_cmd.extend(["--touch-1200", "flash", str(out_path), "--addr", offset, "--direct-boot"])
        res = subprocess.run(flash_cmd, cwd=REPO_ROOT)
        return res.returncode

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
