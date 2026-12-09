#!/usr/bin/env python3
"""Extract the minimal Wi-Fi + BLE RF/baseband archives and newlib runtime from fw-AC79_AIoT_SDK.

Populates third_party/ac79_min/ (gitignored) from third_party/fw-AC79_AIoT_SDK/
with only the 5 whitelisted RF/BT archives, newlib headers/libc/libm, and upstream LICENSE.
"""

from __future__ import annotations

import argparse
import json
import shutil
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parent.parent
SRC_SDK = REPO_ROOT / "third_party" / "fw-AC79_AIoT_SDK"
DST_MIN = REPO_ROOT / "third_party" / "ac79_min"

# Strictly whitelisted prebuilt RF/baseband archives actually linked by platform-ac79.
# Forbidden archives (cpu.a, lwip_2_2_0.a, libmbedtls_3_4_0.a, etc.) are intentionally excluded.
REQUIRED_LIBA = (
    "wl_wifi.a",
    "wl_rf_common.a",
    "wpasupplicant.a",
    "hsm.a",
    "btctrler.a",
)

# Only libc.a and libm.a are needed from SDK newlib (compiler-rt is built by LLVM 23).
REQUIRED_NEWLIB_LIBS = (
    "libc.a",
    "libm.a",
)


def copy_file(src: Path, dst: Path, stats: dict) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    stats["files"] += 1
    stats["bytes"] += src.stat().st_size


def copy_tree(src_dir: Path, dst_dir: Path, stats: dict) -> None:
    if not src_dir.exists():
        raise FileNotFoundError(f"Missing required directory: {src_dir}")
    for item in sorted(src_dir.rglob("*")):
        if item.is_dir():
            continue
        rel = item.relative_to(src_dir)
        copy_file(item, dst_dir / rel, stats)


def extract_sdk(src_sdk: Path = SRC_SDK, dst_min: Path = DST_MIN, clean: bool = True) -> dict:
    if not src_sdk.is_dir():
        raise FileNotFoundError(f"Source SDK directory not found: {src_sdk}")

    if clean and dst_min.exists():
        shutil.rmtree(dst_min)
    dst_min.mkdir(parents=True, exist_ok=True)

    stats = {"files": 0, "bytes": 0, "libs": []}

    # 1. Copy the 5 whitelisted RF/BT prebuilt static libraries
    liba_dir = src_sdk / "cpu" / "wl82" / "liba"
    dst_lib = dst_min / "lib"
    for lib_name in REQUIRED_LIBA:
        src = liba_dir / lib_name
        if not src.is_file():
            raise FileNotFoundError(f"Missing required library: {src}")
        copy_file(src, dst_lib / lib_name, stats)
        stats["libs"].append({"name": lib_name, "bytes": src.stat().st_size})

    # 2. Copy newlib C headers and libc.a / libm.a
    newlib_src = src_sdk / "include_lib" / "newlib"
    newlib_dst = dst_min / "newlib"
    copy_tree(newlib_src / "include", newlib_dst / "include", stats)
    for lib_name in REQUIRED_NEWLIB_LIBS:
        src = newlib_src / "pi32v2-lib" / lib_name
        if not src.is_file():
            raise FileNotFoundError(f"Missing required newlib archive: {src}")
        copy_file(src, newlib_dst / "pi32v2-lib" / lib_name, stats)
        stats["libs"].append({"name": f"newlib/{lib_name}", "bytes": src.stat().st_size})

    # 3. Copy upstream LICENSE for Apache-2.0 provenance
    if (src_sdk / "LICENSE").is_file():
        copy_file(src_sdk / "LICENSE", dst_min / "LICENSE", stats)

    manifest = {
        "source_sdk": str(src_sdk.relative_to(REPO_ROOT)),
        "output_dir": str(dst_min.relative_to(REPO_ROOT)),
        "total_files": stats["files"],
        "total_bytes": stats["bytes"],
        "total_mib": round(stats["bytes"] / (1024 * 1024), 2),
        "retained_libs": stats["libs"],
    }
    (dst_min / "manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--no-clean", action="store_true", help="Do not delete existing third_party/ac79_min before copying")
    args = parser.parse_args()

    manifest = extract_sdk(clean=not args.no_clean)
    print(json.dumps(manifest, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
