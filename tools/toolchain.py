#!/usr/bin/env python3
"""pi32v2-llvm toolchain resolver & auto-downloader (macOS / Linux / Windows).

Default release: jvitkauskas/pi32v2-llvm (pi32v2-23.1.7-2).
Upstream layout:
  <root>/bin/clang(.exe), ld.lld(.exe), llvm-ar(.exe), llvm-objdump(.exe), ...
  <root>/lib/clang/<major>/lib/pi32v2/libclang_rt.builtins.a
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import platform
import shutil
import ssl
import subprocess
import sys
import tarfile
import tempfile
import urllib.error
import urllib.request
import zipfile


UPSTREAM_TAG = "pi32v2-23.1.7-2"
UPSTREAM_VERSION = "23.1.7-2"
UPSTREAM_REPO = "jvitkauskas/pi32v2-llvm"
UPSTREAM_BASE_URL = (
    f"https://github.com/{UPSTREAM_REPO}/releases/download/{UPSTREAM_TAG}"
)

PLATFORM_ARCHIVES = {
    "linux-arm64": f"pi32v2-llvm-{UPSTREAM_VERSION}-linux-arm64.tar.xz",
    "linux-x64": f"pi32v2-llvm-{UPSTREAM_VERSION}-linux-x64.tar.xz",
    "macos-arm64": f"pi32v2-llvm-{UPSTREAM_VERSION}-macos-arm64.tar.xz",
    "macos-x64": f"pi32v2-llvm-{UPSTREAM_VERSION}-macos-x64.tar.xz",
    "windows-x64": f"pi32v2-llvm-{UPSTREAM_VERSION}-windows-x64.zip",
}


def exe_path(path: Path | str) -> str:
    p = str(path)
    if os.name == "nt" and not p.lower().endswith(".exe"):
        return p + ".exe"
    return p


def detect_host_platform() -> str:
    sys_name = sys.platform.lower()
    arch = platform.machine().lower()
    is_x64 = arch in ("x86_64", "amd64")
    is_arm64 = arch in ("arm64", "aarch64")

    if sys_name == "darwin":
        if is_arm64:
            return "macos-arm64"
        if is_x64:
            return "macos-x64"
    elif sys_name.startswith("linux"):
        if is_arm64:
            return "linux-arm64"
        if is_x64:
            return "linux-x64"
    elif sys_name in ("win32", "cygwin", "msys"):
        if is_x64:
            return "windows-x64"

    raise RuntimeError(
        f"Unsupported host platform for prebuilt pi32v2-llvm: {sys.platform}/{platform.machine()}. "
        "Set LLVM23_DIR (or custom_llvm23_dir) to a local build."
    )


def upstream_archive_info(host_platform: str | None = None) -> tuple[str, str, str]:
    plat = host_platform or detect_host_platform()
    if plat not in PLATFORM_ARCHIVES:
        raise RuntimeError(f"Unknown host platform key: {plat}")
    archive_name = PLATFORM_ARCHIVES[plat]
    dir_name = f"pi32v2-llvm-{UPSTREAM_VERSION}-{plat}"
    url = f"{UPSTREAM_BASE_URL}/{archive_name}"
    return dir_name, archive_name, url


def find_compiler_rt(llvm_root: Path | str) -> Path:
    root = Path(llvm_root)
    upstream_hits = sorted(root.glob("lib/clang/*/lib/pi32v2/libclang_rt.builtins.a"))
    if upstream_hits:
        return upstream_hits[-1]
    raise FileNotFoundError(
        f"Missing compiler-rt builtins under {root} "
        "(expected lib/clang/*/lib/pi32v2/libclang_rt.builtins.a)"
    )


def _is_valid_toolchain(root: Path) -> bool:
    clang = Path(exe_path(root / "bin" / "clang"))
    lld = Path(exe_path(root / "bin" / "ld.lld"))
    if not (clang.is_file() and lld.is_file()):
        return False
    try:
        find_compiler_rt(root)
        return True
    except FileNotFoundError:
        return False


def _ssl_context() -> ssl.SSLContext:
    try:
        import certifi  # pylint: disable=import-outside-toplevel
        return ssl.create_default_context(cafile=certifi.where())
    except Exception:
        return ssl.create_default_context()


def _download_file(url: str, dst: Path) -> None:
    print(f"[ac79] Downloading {url}")
    req = urllib.request.Request(url, headers={"User-Agent": "platform-ac79/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=120, context=_ssl_context()) as resp, open(dst, "wb") as out:
            total = int(resp.headers.get("Content-Length") or 0)
            downloaded = 0
            last_pct = -1
            while True:
                chunk = resp.read(256 * 1024)
                if not chunk:
                    break
                out.write(chunk)
                downloaded += len(chunk)
                if total > 0:
                    pct = int(downloaded * 100 / total)
                    if pct >= last_pct + 10 or pct == 100:
                        last_pct = pct
                        sys.stdout.write(
                            f"\r[ac79]   {pct:3d}% ({downloaded / (1024 * 1024):.1f} / {total / (1024 * 1024):.1f} MiB)"
                        )
                        sys.stdout.flush()
        if total > 0:
            sys.stdout.write("\n")
        return
    except (urllib.error.URLError, ssl.SSLError):
        curl_bin = shutil.which("curl")
        if not curl_bin:
            raise
        print("[ac79] Retrying download with system curl...")
        res = subprocess.run([curl_bin, "-fL", "--progress-bar", "-o", str(dst), url])
        if res.returncode != 0:
            raise RuntimeError(f"curl failed with exit code {res.returncode} while downloading {url}")


def _extract_archive(archive_path: Path, staging_dir: Path) -> None:
    print(f"[ac79] Extracting {archive_path.name}...")
    if archive_path.name.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            zf.extractall(staging_dir)
    else:
        with tarfile.open(archive_path, "r:xz") as tf:
            if sys.version_info >= (3, 12):
                tf.extractall(staging_dir, filter="data")
            else:
                tf.extractall(staging_dir)


def resolve_toolchain(
    explicit_dir: str = "",
    project_dir: Path | str | None = None,
    cache_dir: Path | str | None = None,
    auto_download: bool = True,
) -> Path:
    override = explicit_dir.strip() or os.environ.get("LLVM23_DIR", "").strip()
    if override:
        root = Path(override)
        if not root.is_absolute() and project_dir is not None:
            root = (Path(project_dir) / root).resolve()
        else:
            root = root.resolve()
        if not _is_valid_toolchain(root):
            raise FileNotFoundError(
                f"Invalid LLVM23_DIR toolchain at {root} "
                "(missing bin/clang, bin/ld.lld, or lib/clang/*/lib/pi32v2/libclang_rt.builtins.a)"
            )
        return root

    dir_name, archive_name, url = upstream_archive_info()
    if cache_dir is not None:
        base_cache = Path(cache_dir).resolve()
    elif project_dir is not None:
        base_cache = (Path(project_dir) / ".pio" / "toolchain").resolve()
    else:
        base_cache = (Path.home() / ".cache" / "pi32v2-llvm").resolve()

    target_dir = base_cache / dir_name
    source_marker = target_dir / ".source_url"
    if (
        _is_valid_toolchain(target_dir)
        and source_marker.is_file()
        and source_marker.read_text(encoding="utf-8").strip() == url
    ):
        return target_dir

    if not auto_download:
        raise FileNotFoundError(
            f"Toolchain not found at {target_dir} (auto-download disabled)"
        )

    base_cache.mkdir(parents=True, exist_ok=True)
    tmp_dir = Path(tempfile.mkdtemp(prefix="pi32v2-dl-", dir=str(base_cache)))
    try:
        archive_path = tmp_dir / archive_name
        _download_file(url, archive_path)
        extract_root = tmp_dir / "extract"
        extract_root.mkdir(parents=True, exist_ok=True)
        _extract_archive(archive_path, extract_root)

        candidate = extract_root / dir_name
        if not _is_valid_toolchain(candidate):
            subdirs = [p for p in extract_root.iterdir() if p.is_dir()]
            if len(subdirs) == 1 and _is_valid_toolchain(subdirs[0]):
                candidate = subdirs[0]
            else:
                raise RuntimeError(
                    f"Extracted archive {archive_name} did not contain expected layout ({dir_name}/bin/clang)"
                )

        if target_dir.exists():
            shutil.rmtree(target_dir)
        shutil.move(str(candidate), str(target_dir))
        (target_dir / ".source_url").write_text(url + "\n", encoding="utf-8")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)

    print(f"[ac79] Toolchain ready: {target_dir}")
    return target_dir


def main() -> int:
    ap = argparse.ArgumentParser(description="Resolve or download upstream pi32v2-llvm toolchain")
    ap.add_argument("--llvm23-dir", default="", help="Optional local toolchain override")
    ap.add_argument("--cache-dir", default="", help="Optional cache directory")
    ap.add_argument("--no-download", action="store_true", help="Do not download if missing")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parent.parent
    root = resolve_toolchain(
        explicit_dir=args.llvm23_dir,
        project_dir=repo_root,
        cache_dir=args.cache_dir or None,
        auto_download=not args.no_download,
    )
    rt = find_compiler_rt(root)
    print(f"root={root}")
    print(f"compiler_rt={rt}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
