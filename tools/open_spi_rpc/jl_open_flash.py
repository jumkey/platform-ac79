#!/usr/bin/env python3
"""
Open-source stateless SPI0 NOR Flash tool for JieLi WL82 (AC791N) Mask ROM.
Zero closed-source wl82loader.bin, zero third-party pip packages, zero watchdog drops.
"""
import argparse
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from jltech.cipher import cipher_bytes, jl_crc_cipher
from jltech.uboot import JL_MSCDevice, JL_UBOOT
from jltech.utils import anyint, hexdump

STUB_ADDR     = 0x01C10000
RPC_HDR_ADDR  = 0x01C11000
RPC_DATA_ADDR = 0x01C11020
RPC_MAX_LEN   = 16384

RPC_MAGIC_REQ = 0x52504331  # "RPC1"
RPC_MAGIC_OK  = 0x4F4B4159  # "OKAY"

RPC_CMD_HOLD_PC0      = 1
RPC_CMD_READ_JEDEC_ID = 2
RPC_CMD_READ_FLASH    = 3
RPC_CMD_ERASE_FLASH   = 4
RPC_CMD_WRITE_FLASH   = 5

ERR_NAMES = {
    0xE000: "ERR_BAD_MAGIC",
    0xE001: "ERR_BAD_CRC (host->SRAM mismatch)",
    0xE002: "ERR_WRITE_PROT (Flash SR1 BP bits set)",
    0xE003: "ERR_BAD_ALIGN",
    0xE004: "ERR_BAD_LEN",
    0xE005: "ERR_WIP_TIMEOUT",
    0xE006: "ERR_VERIFY_CRC (SPI0 readback CRC mismatch)",
    0xE0FF: "ERR_BAD_CMD",
}

BOOTLOADER_PROTECT_END = 0x6000
KEY_MAC_TAIL_SIZE = 0x2000

STUB_BIN = os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    "bootloader",
    "pc0_spi_stub.bin",
)
if not os.path.isfile(STUB_BIN):
    STUB_BIN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stub.bin")


class OpenSpiRpc:
    def __init__(self, uboot: JL_UBOOT, encrypt: bool = True):
        self.uboot = uboot
        self.encrypt = encrypt

    def mem_write(self, addr: int, data: bytes, block_size: int = 512):
        off = 0
        while off < len(data):
            blk = data[off : off + block_size]
            if self.encrypt:
                blk = cipher_bytes(jl_crc_cipher, blk)
            self.uboot.mem_write(addr + off, blk)
            off += len(blk)

    def mem_read(self, addr: int, length: int, block_size: int = 512) -> bytes:
        out = bytearray()
        off = 0
        while off < length:
            n = min(block_size, length - off)
            blk = self.uboot.mem_read(addr + off, n)
            if self.encrypt:
                blk = cipher_bytes(jl_crc_cipher, blk)
            out.extend(blk)
            off += n
        return bytes(out)

    def load_stub(self, stub_path: str = STUB_BIN):
        with open(stub_path, "rb") as f:
            stub = f.read()
        self.mem_write(STUB_ADDR, stub)
        return len(stub)

    def call(self, cmd: int, addr: int = 0, length: int = 0, rsv0: int = 0, rsv1: int = 0):
        hdr = struct.pack("<IIIIIIII", RPC_MAGIC_REQ, cmd, addr, length, 0, 0, rsv0, rsv1)
        self.mem_write(RPC_HDR_ADDR, hdr)
        self.uboot.mem_jump(STUB_ADDR, 0)
        resp = self.mem_read(RPC_HDR_ADDR, 32)
        magic, _cmd, _addr, _len, r0, r1, out_rsv0, out_rsv1 = struct.unpack("<IIIIIIII", resp)
        if magic != RPC_MAGIC_OK:
            err_name = ERR_NAMES.get(r0, f"0x{r0:08x}")
            raise RuntimeError(
                f"RPC cmd={cmd} failed (magic=0x{magic:08x}, err={err_name}, info=0x{r1:08x}, rsv0=0x{out_rsv0:08x})"
            )
        return r0, r1, out_rsv0, out_rsv1

    def hold_pc0(self):
        return self.call(RPC_CMD_HOLD_PC0)

    def read_jedec_id(self, spi_con: int = 0):
        return self.call(RPC_CMD_READ_JEDEC_ID, rsv0=((spi_con & 0xFF) << 8))

    def read_flash(self, addr: int, length: int, mode: int = 2, fast: bool = False, spi_con: int = 0):
        out = bytearray()
        cur = addr
        rem = length
        rsv0 = (mode & 3) | (0x10 if fast else 0) | ((spi_con & 0xFF) << 8)
        while rem > 0:
            chunk = min(RPC_MAX_LEN, rem)
            got, _, _, _ = self.call(RPC_CMD_READ_FLASH, cur, chunk, rsv0=rsv0)
            out.extend(self.mem_read(RPC_DATA_ADDR, got))
            cur += got
            rem -= got
        return bytes(out)

    def erase_range(self, addr: int, length: int, mode: int = 2, spi_con: int = 0, progress_cb=None):
        if (addr & 0xFFF) != 0 or (length & 0xFFF) != 0 or length <= 0:
            raise ValueError("erase address and length must be non-zero 4 KiB-aligned")
        cur = addr
        done = 0
        rsv0 = (mode & 3) | ((spi_con & 0xFF) << 8)
        last_first4 = 0
        while done < length:
            rem = length - done
            step = 65536 if ((cur & 0xFFFF) == 0 and rem >= 65536) else 4096
            _, first4, _, _ = self.call(RPC_CMD_ERASE_FLASH, cur, step, rsv0=rsv0)
            last_first4 = first4
            cur += step
            done += step
            if progress_cb:
                progress_cb(done, length)
        return last_first4

    def write_chunk(self, addr: int, data: bytes, mode: int = 2, spi_con: int = 0) -> int:
        if not data or len(data) > RPC_MAX_LEN:
            raise ValueError(f"write_chunk len must be 1..{RPC_MAX_LEN}")
        crc = zlib.crc32(data) & 0xFFFFFFFF
        self.mem_write(RPC_DATA_ADDR, data)
        rsv0 = (mode & 3) | ((spi_con & 0xFF) << 8)
        got, rb_crc, _, _ = self.call(RPC_CMD_WRITE_FLASH, addr, len(data), rsv0=rsv0, rsv1=crc)
        if got != len(data) or rb_crc != crc:
            raise RuntimeError(f"write verify mismatch at 0x{addr:06x}: got={got}, crc=0x{crc:08x}, rb=0x{rb_crc:08x}")
        return crc


def check_flash_bounds(addr: int, length: int, cap: int, allow_protected: bool):
    if addr < 0 or length <= 0:
        raise ValueError(f"Invalid Flash range: 0x{addr:x} + 0x{length:x}")
    if cap > 0 and addr + length > cap:
        raise ValueError(f"Range 0x{addr:06x}..0x{addr + length:06x} exceeds Flash capacity 0x{cap:06x}")
    if allow_protected:
        return
    if addr < BOOTLOADER_PROTECT_END:
        raise ValueError(
            f"Refusing to modify bootloader region (< 0x{BOOTLOADER_PROTECT_END:06x}); pass --allow-protected to override"
        )
    if cap >= KEY_MAC_TAIL_SIZE and (addr + length) > (cap - KEY_MAC_TAIL_SIZE):
        raise ValueError(
            f"Refusing to modify key_mac tail region (>= 0x{cap - KEY_MAC_TAIL_SIZE:06x}); pass --allow-protected to override"
        )


def main() -> int:
    ap = argparse.ArgumentParser(description="Open-source stateless SPI0 Flash tool over WL82 Mask ROM")
    ap.add_argument("--device", default=None, help="Device path (e.g. usb:4c4a:8057, /dev/sg2, \\\\.\\E:)")
    ap.add_argument("--raw", action="store_true", help="Disable MengLi encryption (for WL80 / plaintext ROM)")
    ap.add_argument("--hold-pc0", action="store_true", help="Latch PC0 high before running the command")
    ap.add_argument("--mode", type=int, default=None, choices=[0, 1, 2, 3], help="Override SPI0 probe mode (0..3)")
    ap.add_argument("--spi-con", type=anyint, default=0, help="Override SPI0->CON low byte (default: 0x28)")
    ap.add_argument("--stub", default=STUB_BIN, help="Path to custom stub.bin (for testing)")
    ap.add_argument("--fast", action="store_true", help="Use Fast Read (0x0B + dummy) instead of 0x03")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("hold-pc0", help="Latch PC0 high (replaces pc0_high.bin)")
    sub.add_parser("id", help="Read SPI NOR Flash JEDEC ID and capacity")

    p_dump = sub.add_parser("dump", help="Hexdump SPI NOR Flash")
    p_dump.add_argument("address", type=anyint)
    p_dump.add_argument("length", type=anyint, nargs="?", default=256)

    p_read = sub.add_parser("read", help="Read SPI NOR Flash to file")
    p_read.add_argument("address", type=anyint)
    p_read.add_argument("length", type=anyint)
    p_read.add_argument("output")

    p_erase = sub.add_parser("erase", help="Erase SPI NOR Flash range (4 KiB-aligned)")
    p_erase.add_argument("address", type=anyint)
    p_erase.add_argument("length", type=anyint)
    p_erase.add_argument("--allow-protected", action="store_true", help="Allow erasing <0x6000 or key_mac tail")

    p_write = sub.add_parser("write", help="Write file to SPI NOR Flash (with in-stub CRC32 verify)")
    p_write.add_argument("address", type=anyint)
    p_write.add_argument("input")
    p_write.add_argument("--no-erase", action="store_true", help="Skip automatic 4 KiB sector erase before writing")
    p_write.add_argument("--verify", action="store_true", help="Also read back entire written range to host and compare")
    p_write.add_argument("--allow-protected", action="store_true", help="Allow writing <0x6000 or key_mac tail")

    args = ap.parse_args()

    devpath = args.device
    if devpath is None:
        from jldevfind import choose_jl_device
        devpath = choose_jl_device()
        if devpath is None:
            return 1

    with JL_MSCDevice(devpath) as msc:
        rpc = OpenSpiRpc(JL_UBOOT(msc.dev), encrypt=not args.raw)
        sz = rpc.load_stub(args.stub)
        print(f"[open-spi-rpc] loaded open stub ({sz} B) at 0x{STUB_ADDR:08x}")

        if args.hold_pc0 or args.cmd == "hold-pc0":
            out_reg, _, _, _ = rpc.hold_pc0()
            print(f"[open-spi-rpc] PC0 latched high (PORTC.OUT=0x{out_reg:08x})")
            if args.cmd == "hold-pc0":
                return 0

        jedec, cap, mode, sr_pack = rpc.read_jedec_id(spi_con=args.spi_con)
        sr1 = sr_pack & 0xFF
        sr2 = (sr_pack >> 8) & 0xFF
        sr3 = (sr_pack >> 16) & 0xFF
        if args.cmd == "id":
            print(
                f"[open-spi-rpc] JEDEC ID = 0x{jedec:06x}, capacity = {cap} B ({cap // 1024} KiB), "
                f"SR1=0x{sr1:02x} SR2=0x{sr2:02x} SR3=0x{sr3:02x}"
            )
            return 0
        if args.mode is not None:
            mode = args.mode
        elif mode == 0xFF:
            print(f"[open-spi-rpc] WARNING: Flash probe failed (sr=0x{sr_pack:08x}), falling back to mode=2")
            mode = 2

        if args.cmd == "dump":
            data = rpc.read_flash(args.address, args.length, mode=mode, fast=args.fast, spi_con=args.spi_con)
            hexdump(data, base=args.address)
            return 0

        if args.cmd == "read":
            total = args.length
            cur = args.address
            done = 0
            with open(args.output, "wb") as fh:
                while done < total:
                    chunk = min(RPC_MAX_LEN, total - done)
                    buf = rpc.read_flash(cur, chunk, mode=mode, fast=args.fast, spi_con=args.spi_con)
                    fh.write(buf)
                    cur += len(buf)
                    done += len(buf)
                    pct = done * 100.0 / total if total else 100.0
                    print(f"\r[open-spi-rpc] reading: {done}/{total} B ({pct:5.1f}%)", end="", flush=True)
            print(f"\n[open-spi-rpc] saved -> {args.output}")
            return 0

        if args.cmd == "erase":
            check_flash_bounds(args.address, args.length, cap, args.allow_protected)
            first4 = rpc.erase_range(
                args.address,
                args.length,
                mode=mode,
                spi_con=args.spi_con,
                progress_cb=lambda d, t: print(
                    f"\r[open-spi-rpc] erasing: {d}/{t} B ({d * 100.0 / t:5.1f}%)", end="", flush=True
                ),
            )
            print(f"\n[open-spi-rpc] erase complete (first4=0x{first4:08x})")
            return 0

        if args.cmd == "write":
            with open(args.input, "rb") as fh:
                payload = fh.read()
            if not payload:
                raise ValueError("Input file is empty")
            total = len(payload)
            erase_len = ((total + 4095) // 4096) * 4096
            check_len = total if args.no_erase else erase_len
            check_flash_bounds(args.address, check_len, cap, args.allow_protected)

            if not args.no_erase:
                if (args.address & 0xFFF) != 0:
                    raise ValueError("write address must be 4 KiB-aligned unless --no-erase is specified")
                rpc.erase_range(
                    args.address,
                    erase_len,
                    mode=mode,
                    spi_con=args.spi_con,
                    progress_cb=lambda d, t: print(
                        f"\r[open-spi-rpc] erasing: {d}/{t} B ({d * 100.0 / t:5.1f}%)", end="", flush=True
                    ),
                )
                print()

            done = 0
            while done < total:
                chunk = payload[done : done + RPC_MAX_LEN]
                if not args.no_erase and chunk == (b"\xff" * len(chunk)):
                    done += len(chunk)
                else:
                    rpc.write_chunk(args.address + done, chunk, mode=mode, spi_con=args.spi_con)
                    done += len(chunk)
                pct = done * 100.0 / total
                print(f"\r[open-spi-rpc] writing (CRC verified): {done}/{total} B ({pct:5.1f}%)", end="", flush=True)
            print()

            if args.verify:
                rb = bytearray()
                vdone = 0
                while vdone < total:
                    vchunk = min(RPC_MAX_LEN, total - vdone)
                    rb.extend(rpc.read_flash(args.address + vdone, vchunk, mode=mode, fast=args.fast, spi_con=args.spi_con))
                    vdone += vchunk
                    print(f"\r[open-spi-rpc] verifying: {vdone}/{total} B ({vdone * 100.0 / total:5.1f}%)", end="", flush=True)
                print()
                if bytes(rb) != payload:
                    for off in range(total):
                        if rb[off] != payload[off]:
                            raise RuntimeError(
                                f"Host verify mismatch at +0x{off:x} (flash 0x{args.address + off:06x}): "
                                f"expected 0x{payload[off]:02x}, got 0x{rb[off]:02x}"
                            )
                print(f"[open-spi-rpc] host verify OK ({total} B)")
            return 0

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
