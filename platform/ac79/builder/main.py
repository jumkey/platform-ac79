import glob
import os
import subprocess
import sys

from SCons.Script import AlwaysBuild, Builder, Default, DefaultEnvironment

env = DefaultEnvironment()
board = env.BoardConfig()

PROJECT_DIR = env.subst("$PROJECT_DIR")
LLVM23_DIR = str(env.GetProjectOption("custom_llvm23_dir", "")).strip() or os.environ.get("LLVM23_DIR", "").strip()

tools_dir = os.path.join(PROJECT_DIR, "tools")
if tools_dir not in sys.path:
    sys.path.insert(0, tools_dir)
import chip_config as ac79_chip_config  # pylint: disable=import-outside-toplevel
import toolchain as ac79_toolchain  # pylint: disable=import-outside-toplevel

BOARD_CHIP = str(board.get("build.chip", "")).strip()
CHIP_PROFILE = ac79_chip_config.load_chip_profile(PROJECT_DIR, BOARD_CHIP) if BOARD_CHIP else {}
CHIP_DEFINES = ac79_chip_config.chip_cpp_defines(CHIP_PROFILE) if CHIP_PROFILE else []

BOARD_MCPU = str(board.get("build.mcpu", CHIP_PROFILE.get("mcpu", "r3"))).strip()
BOARD_F_CPU = str(board.get("build.f_cpu", CHIP_PROFILE.get("f_cpu", "320000000L"))).strip()
BOARD_SDRAM_SIZE = int(board.get("build.sdram_size", CHIP_PROFILE.get("sdram_size", 2097152)))
BOARD_XIP_BASE = str(board.get("build.xip_base", "0x02000120")).strip()
BOARD_CHIP_KEY = str(board.get("build.chip_key", "0x14fa")).strip()
UPLOAD_OFFSET = str(board.get("upload.offset_address", "0x346000")).strip()
BOARD_HWIDS = board.get("build.hwids", [["0x4C4A", "0x4156"], ["0x4C4A", "0x4157"]])

_ldscript_raw = str(board.get("build.ldscript", "board/bank2_xip.ld")).strip()
BOARD_LDSCRIPT = _ldscript_raw if os.path.isabs(_ldscript_raw) else os.path.abspath(os.path.join(PROJECT_DIR, _ldscript_raw))


def _resolve_opt_path(option_name, env_var):
    val = str(env.GetProjectOption(option_name, "")).strip() or os.environ.get(env_var, "").strip()
    if not val:
        return ""
    return val if os.path.isabs(val) else os.path.abspath(os.path.join(PROJECT_DIR, val))


CUSTOM_BASE_FLASH = _resolve_opt_path("custom_base_flash", "AC79_BASE_FLASH")
CUSTOM_EMU_BIN = _resolve_opt_path("custom_emu_bin", "AC79_EMU_BIN")

PACK_SCRIPT = os.path.join(PROJECT_DIR, "tools", "pack_app.py")
ELF2BIN_SCRIPT = os.path.join(PROJECT_DIR, "tools", "elf2bin.py")
FLASH_SCRIPT = os.path.join(PROJECT_DIR, "tools", "cdc_flash.py")


def _exe(path):
    if os.name == "nt" and not path.lower().endswith(".exe"):
        return path + ".exe"
    return path


def _parse_hwids(raw_hwids):
    pairs = []
    for item in raw_hwids or []:
        if isinstance(item, (list, tuple)) and len(item) == 2:
            try:
                pairs.append((int(str(item[0]), 0), int(str(item[1]), 0)))
            except ValueError:
                pass
    return pairs


def _find_upload_port():
    explicit = env.subst("$UPLOAD_PORT").strip()
    if explicit:
        return explicit

    hwid_pairs = _parse_hwids(BOARD_HWIDS)
    try:
        from serial.tools import list_ports  # pylint: disable=import-outside-toplevel
        ports_by_hwid = {pair: [] for pair in hwid_pairs}
        for info in list_ports.comports():
            key = (info.vid, info.pid)
            if key in ports_by_hwid:
                ports_by_hwid[key].append(info.device)
        for pair in hwid_pairs:
            if ports_by_hwid[pair]:
                return sorted(ports_by_hwid[pair])[0]
    except Exception:
        pass

    if os.name == "posix":
        for preferred in ("/dev/cu.usbmodemWL8200011", "/dev/cu.usbmodemAC79APP11"):
            if os.path.exists(preferred):
                return preferred
        for pattern in ("/dev/cu.usbmodem*", "/dev/ttyACM*"):
            ports = sorted(glob.glob(pattern))
            if ports:
                return ports[0]

    sys.stderr.write(
        f"[ac79] Error: no AC79 USB CDC device found (hwids={BOARD_HWIDS}); "
        "plug in device or set upload_port in platformio.ini\n"
    )
    env.Exit(1)


def _upload_firmware(target, source, env):  # pylint: disable=unused-argument
    bank2_path = str(source[0])
    port = _find_upload_port()
    print(f"[ac79] Flashing Bank 2 ({UPLOAD_OFFSET}) via {port}...")
    r = subprocess.run([
        sys.executable, FLASH_SCRIPT,
        "--port", port,
        "--touch-1200",
        "flash", bank2_path,
        "--addr", UPLOAD_OFFSET,
        "--direct-boot",
    ], cwd=PROJECT_DIR)
    if r.returncode != 0:
        env.Exit(r.returncode)
    return 0


def _run_emu(target, source, env):  # pylint: disable=unused-argument
    emu_bin = CUSTOM_EMU_BIN
    emu_img = os.path.join(env.subst("$BUILD_DIR"), "emu_8m.bin")
    if not emu_bin or not os.path.isfile(emu_bin):
        sys.stderr.write(
            "[ac79] Error: emulator binary not configured or not found; "
            "set custom_emu_bin in platformio.ini or AC79_EMU_BIN\n"
        )
        env.Exit(1)
    if not os.path.isfile(emu_img):
        sys.stderr.write(
            f"[ac79] Error: emulator flash image not found at {emu_img}; "
            "set custom_base_flash in platformio.ini or AC79_BASE_FLASH\n"
        )
        env.Exit(1)
    r = subprocess.run([emu_bin, "--headless", "--uboot", emu_img], cwd=PROJECT_DIR)
    return r.returncode



pio_core_dir = env.subst("$PROJECT_CORE_DIR").strip()
cache_dir = (
    os.path.join(pio_core_dir, "packages", "toolchain-pi32v2-llvm")
    if pio_core_dir
    else os.path.join(PROJECT_DIR, ".pio", "toolchain")
)
llvm_root = str(
    ac79_toolchain.resolve_toolchain(
        explicit_dir=LLVM23_DIR,
        project_dir=PROJECT_DIR,
        cache_dir=cache_dir,
        auto_download=True,
    )
)
llvm_bin = os.path.join(llvm_root, "bin")

newlib_root = os.path.join(PROJECT_DIR, "third_party", "ac79_min", "newlib")
lib_c = os.path.join(newlib_root, "pi32v2-lib", "libc.a")
lib_m = os.path.join(newlib_root, "pi32v2-lib", "libm.a")
if not (os.path.isdir(os.path.join(newlib_root, "include")) and os.path.isfile(lib_c) and os.path.isfile(lib_m)):
    sys.stderr.write(
        "[ac79] Error: missing third_party/ac79_min/newlib (run python3 tools/extract_sdk.py first)\n"
    )
    env.Exit(1)

cc = _exe(os.path.join(llvm_bin, "clang"))
cxx = _exe(os.path.join(llvm_bin, "clang++"))
ld = _exe(os.path.join(llvm_bin, "ld.lld"))
ar = _exe(os.path.join(llvm_bin, "llvm-ar"))
objcopy = _exe(os.path.join(llvm_bin, "llvm-objcopy"))
objdump = _exe(os.path.join(llvm_bin, "llvm-objdump"))
compiler_rt = str(ac79_toolchain.find_compiler_rt(llvm_root))

env.Replace(
    AR=ar,
    AS=cc,
    CC=cc,
    CXX=cxx,
    LINK=ld,
    OBJCOPY=objcopy,
    OBJDUMP=objdump,
    PROGSUFFIX=".elf",
    PROGNAME="firmware",
    ARFLAGS=["rcs"],
    RANLIBCOM="",
    RANLIBCOMSTR="",
    ASCOM="$AS $ASFLAGS -c -o $TARGET $SOURCES",
    ASPPCOM="$CC $ASFLAGS $CPPFLAGS $_CPPDEFFLAGS $_CPPINCFLAGS -c -o $TARGET $SOURCES",
    LINKCOM="$LINK -o $TARGET --start-group $SOURCES $_LIBDIRFLAGS $_LIBFLAGS --end-group $AC79_STDLIBS $LINKFLAGS",
    AC79_LLVM_ROOT=llvm_root,
    AC79_NEWLIB_ROOT=newlib_root,
    AC79_STDLIBS=[env.File(lib_c), env.File(lib_m), env.File(compiler_rt)],
    CCFLAGS=[
        "-target", "pi32v2",
        f"-mcpu={BOARD_MCPU}",
        "-Oz",
        "-g",
        "-fno-common",
        "-integrated-as",
        "-ffunction-sections",
        "-fdata-sections",
        "-ffreestanding",
        "-fno-builtin",
        "-Wall",
        "-Werror=return-type",
    ],
    CFLAGS=[
        "-Werror=implicit-function-declaration",
    ],
    CXXFLAGS=[
        "-x", "c++",
        "-std=c++14",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-threadsafe-statics",
        "-I" + os.path.join(PROJECT_DIR, "core", "cxx_compat"),
    ],
    ASFLAGS=[
        "-target", "pi32v2",
        f"-mcpu={BOARD_MCPU}",
        "-g",
        "-integrated-as",
    ],
    CPPDEFINES=[
        ("ARDUINO", "100"),
        ("F_CPU", BOARD_F_CPU),
        ("MBEDTLS_CONFIG_FILE", env.StringifyMacro("mbedtls_config.h")),
        "LFS_NO_DEBUG",
        "LFS_NO_WARN",
        "LFS_NO_ERROR",
        "LFS_NO_ASSERT",
        *CHIP_DEFINES,
    ],
    LDSCRIPT_PATH=BOARD_LDSCRIPT,
    LINKFLAGS=[
        f"--plugin-opt=mcpu={BOARD_MCPU}",
        "-mllvm=-pi32v2-large-program",
        "--gc-sections",
        f"--defsym=__AC79_SDRAM_SIZE={BOARD_SDRAM_SIZE}",
        "-Map=${TARGET.base}.map",
    ],
    SRC_FILTER=["+<*>", "-<llvm23_fastmath_kernels.c>"],
)

env.Append(
    BUILDERS=dict(
        ElfToBin=Builder(
            action=env.VerboseAction(
                lambda target, source, env: subprocess.call(
                    [sys.executable, ELF2BIN_SCRIPT, str(source[0]), str(target[0]), "--base", BOARD_XIP_BASE],
                    cwd=PROJECT_DIR,
                ),
                "Building $TARGET",
            ),
            suffix=".bin",
        )
    )
)

target_elf = env.BuildProgram()
target_bin = env.ElfToBin(os.path.join("$BUILD_DIR", "firmware"), target_elf)


def _pack_bank2(target, source, env):  # pylint: disable=unused-argument
    cmd = [sys.executable, PACK_SCRIPT, "--app", str(source[0]), "--out", str(target[0])]
    if CUSTOM_BASE_FLASH and os.path.isfile(CUSTOM_BASE_FLASH) and os.access(CUSTOM_BASE_FLASH, os.R_OK):
        cmd.extend(["--base-flash", CUSTOM_BASE_FLASH, "--emu-out", os.path.join(env.subst("$BUILD_DIR"), "emu_8m.bin")])
    else:
        cmd.extend(["--chip-key", BOARD_CHIP_KEY])
    return subprocess.call(cmd, cwd=PROJECT_DIR)


target_bank2 = env.Command(
    os.path.join("$BUILD_DIR", "app_bank2.bin"),
    target_bin,
    env.VerboseAction(_pack_bank2, "Packing Bank 2 JLFS image $TARGET"),
)

target_buildprog = env.Alias("buildprog", target_bank2)
AlwaysBuild(target_buildprog)

env.AddPlatformTarget("upload", target_bank2, _upload_firmware, "Upload Bank 2 via USB CDC")
env.AddPlatformTarget("emu", target_bank2, _run_emu, "Run xiaodu headless emulator")

Default([target_buildprog])
