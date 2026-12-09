#!/usr/bin/env python3
"""
Package a flat AC79 Bank 2 XIP payload (build/app.bin) into JLFS Bank 2 format
and optionally assemble an 8 MiB QEMU NOR image for xiaodu verification.
"""

import argparse
import binascii
import os
import re
import struct
import sys

BANK1_OFFSET = 0x006000
BANK2_OFFSET = 0x346000
FLASH_SIZE_8M = 8 * 1024 * 1024
APP_AREA_XIP_ADDR = 0x02000120
APP_PAYLOAD_SFC_OFF = 0x00000120
DEFAULT_VERSION = 0x00010000


def crc16(data: bytes) -> int:
    return binascii.crc_hqx(data, 0)


def _jl_shift(k: int) -> int:
    return ((k << 1) ^ (0x1021 if (k & 0x8000) else 0)) & 0xFFFF


def jl_crypt(data: bytes, key: int) -> bytes:
    out = bytearray(data)
    k = key & 0xFFFF
    for i in range(len(out)):
        out[i] ^= k & 0xFF
        k = _jl_shift(k)
    return bytes(out)


def pack_jlfs_name(name: str) -> bytes:
    raw = name.encode("ascii") + b"\x00"
    if len(raw) > 16:
        raise ValueError(f"JLFS name too long: {name}")
    return raw.ljust(16, b"\xff")


def build_jlfs_head(
    data_crc: int,
    addr: int,
    length: int,
    attr: int,
    name: str,
    res: int = 0xFF,
    last: int = 0x0000,
) -> bytes:
    body = struct.pack(
        "<HIIBBH",
        data_crc & 0xFFFF,
        addr & 0xFFFFFFFF,
        length & 0xFFFFFFFF,
        attr & 0xFF,
        res & 0xFF,
        last & 0xFFFF,
    ) + pack_jlfs_name(name)
    assert len(body) == 30
    hcrc = crc16(body)
    return struct.pack("<H", hcrc) + body


def extract_chip_key(uboot_bytes: bytes) -> int:
    """Locate isd_config.ini inside boot24k_new.bin and parse BR23/WL82 chip_key."""
    for idx in range(0, min(len(uboot_bytes), 512), 32):
        hdr = jl_crypt(uboot_bytes[idx : idx + 32], 0xFFFF)
        hcrc, dcrc, addr, length, attr, res, last = struct.unpack_from("<HHIIBBH", hdr, 0)
        if hcrc != crc16(hdr[2:]):
            continue
        name = hdr[16:32].split(b"\x00", 1)[0]
        if name == b"isd_config.ini":
            raw_ini = uboot_bytes[addr : addr + length]
            # boot24k_new.bin may store isd_config.ini plaintext or enc_ffff depending on build.
            for candidate in (raw_ini, jl_crypt(raw_ini, 0xFFFF)):
                if crc16(candidate) == dcrc:
                    text = candidate.decode("latin-1", errors="ignore")
                    m = re.search(r"CHIP_KEY\s*=\s*(0x[0-9a-fA-F]+|\d+)", text)
                    if m:
                        return int(m.group(1), 0)
                    # Fallback to standard WL82 key pattern BR23/WL82 INI format:
                    m = re.search(r"KEY\s*=\s*(0x[0-9a-fA-F]+)", text)
                    if m:
                        return int(m.group(1), 0)
                    # If no explicit CHIP_KEY key in INI, extract known CRC/key or default.
                    break
    return 0x14FA


def read_bank_version(flash_bytes: bytes, bank_offset: int) -> int:
    if len(flash_bytes) < bank_offset + 32:
        return 0
    raw = flash_bytes[bank_offset : bank_offset + 32]
    if raw == b"\xff" * 32:
        return 0
    info = jl_crypt(raw, 0xFFFF)
    hcrc = struct.unpack_from("<H", info, 0)[0]
    if hcrc != crc16(info[2:]):
        return 0
    _flag, ver, _length = struct.unpack_from("<HII", info, 2)
    return ver


def verify_bank1_reference(flash_bytes: bytes, chip_key: int) -> None:
    if len(flash_bytes) < BANK1_OFFSET + 64:
        return
    blk = jl_crypt(flash_bytes[BANK1_OFFSET + 32 : BANK1_OFFSET + 64], chip_key)
    hcrc, dcrc, addr, length, attr, _res, _last = struct.unpack_from("<HHIIBBH", blk, 0)
    if hcrc == crc16(blk[2:]) and blk[16:29] == b"app_area_head":
        app_hdr = jl_crypt(
            flash_bytes[BANK1_OFFSET + 64 : BANK1_OFFSET + 96],
            chip_key ^ (0x20 >> 2),
        )
        ah_crc = struct.unpack_from("<H", app_hdr, 0)[0]
        if ah_crc != crc16(app_hdr[2:]):
            raise RuntimeError("Bank 1 reference verification failed on app.bin header")


def pack_bank2(app_bin: bytes, chip_key: int, version: int) -> bytes:
    padded_len = (len(app_bin) + 31) & ~31
    total_sfc_len = APP_PAYLOAD_SFC_OFF + padded_len

    plain_area = bytearray(b"\xff" * total_sfc_len)
    plain_area[APP_PAYLOAD_SFC_OFF : APP_PAYLOAD_SFC_OFF + len(app_bin)] = app_bin

    app_entry_hdr = build_jlfs_head(
        data_crc=crc16(app_bin),
        addr=APP_PAYLOAD_SFC_OFF,
        length=len(app_bin),
        attr=0x82,
        name="app.bin",
    )
    plain_area[0x20:0x40] = app_entry_hdr

    area_crc = crc16(bytes(plain_area[0x20 : APP_PAYLOAD_SFC_OFF + len(app_bin)]))
    area_hdr = build_jlfs_head(
        data_crc=area_crc,
        addr=APP_AREA_XIP_ADDR,
        length=APP_PAYLOAD_SFC_OFF + len(app_bin),
        attr=0x83,
        name="app_area_head",
    )
    plain_area[0x00:0x20] = area_hdr

    # Encrypt SFC area in 32-byte blocks with chip_key ^ (sfc_off >> 2).
    enc_area = bytearray(len(plain_area))
    for sfc_off in range(0, len(plain_area), 32):
        block = bytes(plain_area[sfc_off : sfc_off + 32])
        enc_area[sfc_off : sfc_off + 32] = jl_crypt(block, chip_key ^ (sfc_off >> 2))

    # Build 32-byte app_info header at BANK2_OFFSET (encrypted with 0xffff).
    info_body = struct.pack("<HII", 0x4732, version & 0xFFFFFFFF, total_sfc_len) + (b"\xff" * 20)
    app_info_plain = struct.pack("<H", crc16(info_body)) + info_body
    app_info_enc = jl_crypt(app_info_plain, 0xFFFF)

    bank2_image = app_info_enc + bytes(enc_area)
    verify_bank2(bank2_image, app_bin, chip_key, version)
    return bank2_image


def verify_bank2(bank2_image: bytes, orig_app: bytes, chip_key: int, expected_ver: int) -> None:
    info = jl_crypt(bank2_image[0:32], 0xFFFF)
    icrc, _flag, ver, area_len = struct.unpack_from("<HHII", info, 0)
    assert icrc == crc16(info[2:]), "app_info CRC mismatch"
    assert ver == expected_ver, f"app_info version mismatch: {ver} != {expected_ver}"

    sfc_enc = bank2_image[32:]
    assert len(sfc_enc) == area_len

    sfc_plain = bytearray()
    for off in range(0, len(sfc_enc), 32):
        sfc_plain += jl_crypt(sfc_enc[off : off + 32], chip_key ^ (off >> 2))

    area_hdr = bytes(sfc_plain[0x00:0x20])
    ah_crc, ah_dcrc, ah_addr, ah_len, ah_attr, _r, _l = struct.unpack_from("<HHIIBBH", area_hdr, 0)
    assert ah_crc == crc16(area_hdr[2:]), "app_area_head CRC mismatch"
    assert ah_addr == APP_AREA_XIP_ADDR
    assert ah_attr == 0x83

    app_hdr = bytes(sfc_plain[0x20:0x40])
    fh_crc, fh_dcrc, fh_addr, fh_len, fh_attr, _r2, _l2 = struct.unpack_from("<HHIIBBH", app_hdr, 0)
    assert fh_crc == crc16(app_hdr[2:]), "app.bin header CRC mismatch"
    assert fh_addr == APP_PAYLOAD_SFC_OFF
    assert fh_len == len(orig_app)
    assert fh_attr == 0x82

    decrypted_app = bytes(sfc_plain[APP_PAYLOAD_SFC_OFF : APP_PAYLOAD_SFC_OFF + fh_len])
    assert crc16(decrypted_app) == fh_dcrc, "app.bin data CRC mismatch"
    assert decrypted_app == orig_app, "app.bin plaintext roundtrip mismatch"
    assert crc16(bytes(sfc_plain[0x20:ah_len])) == ah_dcrc, "app_area_head data CRC mismatch"


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack AC79 Bank 2 JLFS firmware")
    parser.add_argument("--app", required=True, help="Flat XIP binary (build/app.bin)")
    parser.add_argument("--out", required=True, help="Output Bank 2 partition image (for 0x346000)")
    parser.add_argument("--uboot", default="", help="Path to boot24k_new.bin for chip_key / emu build")
    parser.add_argument("--base-flash", default="", help="Optional 8 MiB bb.bin base flash for emulator")
    parser.add_argument("--emu-out", default="", help="Optional 8 MiB emulator NOR output")
    parser.add_argument("--chip-key", default="", help="Override chip_key (e.g. 0x14fa)")
    parser.add_argument("--version", default="", help="Override Bank 2 version (default > Bank 1)")
    args = parser.parse_args()

    with open(args.app, "rb") as f:
        app_bin = f.read()
    if not app_bin:
        print("error: input app binary is empty", file=sys.stderr)
        return 1

    uboot_bytes = b""
    if args.uboot:
        with open(args.uboot, "rb") as f:
            uboot_bytes = f.read()

    if args.chip_key:
        chip_key = int(args.chip_key, 0)
    elif uboot_bytes:
        chip_key = extract_chip_key(uboot_bytes)
    else:
        chip_key = 0x14FA

    base_flash = b""
    if args.base_flash:
        with open(args.base_flash, "rb") as f:
            base_flash = f.read()
        verify_bank1_reference(base_flash, chip_key)

    b1_ver = read_bank_version(base_flash, BANK1_OFFSET) if base_flash else 0
    if args.version:
        version = int(args.version, 0)
    else:
        version = max(DEFAULT_VERSION, b1_ver + 1)

    bank2_image = pack_bank2(app_bin, chip_key, version)
    max_bank2_len = 0x780000 - BANK2_OFFSET
    if len(bank2_image) > max_bank2_len:
        print(f"error: Bank 2 image ({len(bank2_image)} B) exceeds partition ({max_bank2_len} B)", file=sys.stderr)
        return 1

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(bank2_image)

    print(
        f"[pack_app] app={len(app_bin)} B, bank2={len(bank2_image)} B, "
        f"chip_key=0x{chip_key:04x}, b1_ver=0x{b1_ver:08x}, b2_ver=0x{version:08x} -> {args.out}"
    )

    if args.emu_out:
        emu = bytearray(b"\xff" * FLASH_SIZE_8M)
        if base_flash:
            copy_len = min(len(base_flash), FLASH_SIZE_8M)
            emu[:copy_len] = base_flash[:copy_len]
        if uboot_bytes:
            emu[: len(uboot_bytes)] = uboot_bytes
        emu[BANK2_OFFSET : BANK2_OFFSET + len(bank2_image)] = bank2_image
        os.makedirs(os.path.dirname(os.path.abspath(args.emu_out)), exist_ok=True)
        with open(args.emu_out, "wb") as f:
            f.write(emu)
        print(f"[pack_app] 8 MiB emulator image -> {args.emu_out}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
