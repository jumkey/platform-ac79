#!/usr/bin/env python3
"""Host flasher for AC79 uboot.boot USB CDC-ACM bootloader (macOS / Linux / Windows).

Usage:
  python3 tools/cdc_flash.py [--port PORT] info
  python3 tools/cdc_flash.py [--port PORT] dump out.bin [--addr 0x0] [--len 0x6000]
  python3 tools/cdc_flash.py [--port PORT] flash image.bin [--addr 0x346000] [--no-diff] [--direct-boot] [--no-reboot]
  python3 tools/cdc_flash.py [--port PORT] maskrom
  python3 tools/cdc_flash.py [--port PORT] reboot [--direct-boot]
"""
import argparse
import errno
import glob
import os
import struct
import sys
import time

try:
    import select
    import termios
except ImportError:
    select = None
    termios = None

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None

AC79_VID = 0x4C4A
AC79_BL_PID = 0x4156
AC79_APP_PID = 0x4157

_SERIAL_ERRORS = tuple(
    e for e in (OSError, getattr(termios, "error", None), getattr(serial, "SerialException", None)) if e is not None
)


class _PosixSerial:
    """Minimal pyserial-compatible wrapper over POSIX termios for macOS/Linux."""

    def __init__(self, port: str, baudrate: int = 115200, timeout: float = 0.2, flush_on_open: bool = True):
        if termios is None or select is None:
            raise RuntimeError("POSIX termios unavailable; install pyserial (pip install pyserial)")
        baud_map = {
            1200: termios.B1200,
            115200: termios.B115200,
        }
        self.timeout = timeout
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = (attrs[2] & ~termios.CSIZE) | termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0
        baud = baud_map.get(baudrate, termios.B115200)
        attrs[4] = baud
        attrs[5] = baud
        attrs[6][termios.VMIN] = 0
        attrs[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        if flush_on_open:
            termios.tcflush(self.fd, termios.TCIOFLUSH)

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()

    def close(self):
        if self.fd >= 0:
            os.close(self.fd)
            self.fd = -1

    def reset_input_buffer(self):
        termios.tcflush(self.fd, termios.TCIFLUSH)

    def flush(self):
        termios.tcdrain(self.fd)

    def write(self, data: bytes) -> int:
        view = memoryview(data)
        sent = 0
        while sent < len(view):
            try:
                n = os.write(self.fd, view[sent:])
                if n <= 0:
                    raise OSError("short serial write")
                sent += n
            except OSError as exc:
                if exc.errno not in (errno.EAGAIN, errno.EWOULDBLOCK):
                    raise
                _, w, _ = select.select([], [self.fd], [], 2.0)
                if not w:
                    raise TimeoutError("serial write timed out") from exc
        return sent

    def read(self, n: int = 1) -> bytes:
        if n <= 0:
            return b""
        try:
            return os.read(self.fd, n)
        except OSError as exc:
            if exc.errno not in (errno.EAGAIN, errno.EWOULDBLOCK):
                raise
        r, _, _ = select.select([self.fd], [], [], self.timeout)
        if not r:
            return b""
        try:
            return os.read(self.fd, n)
        except OSError as exc:
            if exc.errno in (errno.EAGAIN, errno.EWOULDBLOCK):
                return b""
            raise


def open_serial(port: str, baudrate: int = 115200, timeout: float = 0.2, flush_on_open: bool = True):
    if os.name == "posix" and termios is not None:
        return _PosixSerial(port, baudrate=baudrate, timeout=timeout, flush_on_open=flush_on_open)
    if serial is None:
        raise RuntimeError("pyserial is required on this platform (pip install pyserial)")
    ser = serial.Serial(port=port, baudrate=baudrate, timeout=timeout, write_timeout=2.0)
    if flush_on_open:
        ser.reset_input_buffer()
        ser.reset_output_buffer()
    return ser


def list_candidate_ports(prefer_bootloader: bool = True):
    """Discover AC79 USB CDC ports across macOS, Linux, and Windows."""
    if list_ports is not None:
        bl_ports = []
        app_ports = []
        for info in list_ports.comports():
            if info.vid == AC79_VID and info.pid == AC79_BL_PID:
                bl_ports.append(info.device)
            elif info.vid == AC79_VID and info.pid == AC79_APP_PID:
                app_ports.append(info.device)
        bl_ports.sort()
        app_ports.sort()
        matched = (bl_ports + app_ports) if prefer_bootloader else (app_ports + bl_ports)
        if matched:
            return matched

    if os.name == "posix":
        preferred = (
            ["/dev/cu.usbmodemWL8200011", "/dev/cu.usbmodemAC79APP11"]
            if prefer_bootloader
            else ["/dev/cu.usbmodemAC79APP11", "/dev/cu.usbmodemWL8200011"]
        )
        found = [p for p in preferred if os.path.exists(p)]
        for pattern in ("/dev/cu.usbmodem*", "/dev/ttyACM*"):
            for p in sorted(glob.glob(pattern)):
                if p not in found:
                    found.append(p)
        return found

    return []


def port_exists(port: str) -> bool:
    if os.name == "posix" and port.startswith("/dev/"):
        return os.path.exists(port)
    if list_ports is not None:
        target = port.upper()
        return any(info.device.upper() == target for info in list_ports.comports())
    return os.path.exists(port)


CMD_INFO = 0x01
CMD_READ_FLASH = 0x02
CMD_CRC_SECTORS = 0x03
CMD_ERASE_SECTOR = 0x04
CMD_WRITE_FLASH = 0x05
CMD_REBOOT_APP = 0x06
CMD_REBOOT_ROM = 0x07

BOOT_PROTECT_END = 0x6000
FLAG_ALLOW_BOOT_WRITE = 0x80
FLAG_DIRECT_BOOT = 0x01

STATUS_NAMES = {
    0x00: "OK",
    0x01: "BAD_CRC",
    0x02: "BAD_LEN",
    0x03: "BAD_ADDR",
    0x04: "BAD_CMD",
    0x05: "PROTECTED (boot area < 0x6000)",
}

REASON_NAMES = {
    1: "SOFT_REQUEST (USB_UPDATE_CUSTOM / 1200bps)",
    2: "KEY_COMBO (K6/K9)",
    3: "KEY_PWR_HOLD (K11 >= 1.5s)",
    4: "BOOT_FAILED (app missing/corrupt)",
}


def crc16_ccitt(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


def read_exact(ser, n: int, timeout: float = 5.0) -> bytes:
    buf = bytearray()
    deadline = time.monotonic() + timeout
    while len(buf) < n:
        chunk = ser.read(n - len(buf))
        if chunk:
            buf.extend(chunk)
        elif time.monotonic() > deadline:
            raise TimeoutError(f"timeout waiting for {n} bytes (got {len(buf)})")
    return bytes(buf)


def send_cmd(ser, cmd: int, payload: bytes = b"", timeout: float = 5.0, flags: int = 0) -> bytes:
    body = struct.pack("<BBH", cmd, flags, len(payload)) + payload
    frame = b"\xaa\x55" + body + struct.pack("<H", crc16_ccitt(body))
    ser.write(frame)
    if cmd not in (CMD_REBOOT_APP, CMD_REBOOT_ROM):
        ser.flush()

    # Sync on 0x55 0xAA
    deadline = time.monotonic() + timeout
    state = 0
    while state < 2:
        b = ser.read(1)
        if not b:
            if time.monotonic() > deadline:
                raise TimeoutError("timeout waiting for reply header")
            continue
        if state == 0 and b[0] == 0x55:
            state = 1
        elif state == 1 and b[0] == 0xAA:
            state = 2
        elif b[0] != 0x55:
            state = 0

    hdr = read_exact(ser, 4, timeout)
    rcmd, status, rlen = struct.unpack("<BBH", hdr)
    rpay = read_exact(ser, rlen, timeout) if rlen else b""
    rcrc = struct.unpack("<H", read_exact(ser, 2, timeout))[0]
    exp_crc = crc16_ccitt(hdr + rpay)
    if rcrc != exp_crc:
        raise RuntimeError(f"reply CRC mismatch: got 0x{rcrc:04x}, expected 0x{exp_crc:04x}")
    if rcmd != cmd:
        raise RuntimeError(f"unexpected reply cmd 0x{rcmd:02x} (expected 0x{cmd:02x})")
    if status != 0:
        msg = STATUS_NAMES.get(status, f"0x{status:02x}")
        raise RuntimeError(f"device returned error {msg} (status=0x{status:02x}) for cmd 0x{cmd:02x}")
    return rpay


def get_info(ser, timeout: float = 5.0):
    pay = send_cmd(ser, CMD_INFO, timeout=timeout)
    magic, reason, cap, key, sec = struct.unpack("<4sIIHH", pay)
    if magic != b"AC79":
        raise RuntimeError(f"unexpected magic {magic!r}")
    return reason, cap, key, sec


def wait_port_disappear(port: str, timeout: float = 2.5) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not port_exists(port):
            time.sleep(0.25)
            return True
        time.sleep(0.05)
    return False


def find_bootloader_port(orig_port: str, timeout: float = 6.0) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ports = list_candidate_ports(prefer_bootloader=True)
        if ports:
            time.sleep(0.8)
            return ports[0]
        time.sleep(0.1)
    return orig_port


def _is_app_port(port: str) -> bool:
    if "AC79APP" in port:
        return True
    if list_ports is not None:
        target = port.upper()
        for info in list_ports.comports():
            if info.device.upper() == target:
                return info.vid == AC79_VID and info.pid == AC79_APP_PID
    return False


def touch_1200(port: str) -> str:
    """Trigger 1200 bps soft-reboot cleanly across macOS, Linux, and Windows."""
    if not _is_app_port(port) and port_exists(port):
        ser = None
        try:
            ser = open_serial(port, baudrate=115200, timeout=0.2)
            ser.reset_input_buffer()
            get_info(ser, timeout=0.6)
            return port
        except Exception:
            pass
        finally:
            if ser is not None:
                try:
                    ser.close()
                except _SERIAL_ERRORS:
                    pass

    try:
        with open_serial(port, baudrate=1200, timeout=0.5, flush_on_open=False):
            time.sleep(0.05)
    except _SERIAL_ERRORS:
        pass

    wait_port_disappear(port, timeout=3.0)
    return find_bootloader_port(port, timeout=6.0)


def open_serial_retry(port: str, baudrate: int = 115200, timeout: float = 0.2, wait_sec: float = 5.0):
    deadline = time.monotonic() + wait_sec
    last_err = None
    while True:
        if not port_exists(port):
            if time.monotonic() >= deadline:
                raise FileNotFoundError(f"serial port {port} did not appear")
            time.sleep(0.2)
            continue
        try:
            return open_serial(port, baudrate=baudrate, timeout=timeout)
        except Exception as exc:
            last_err = exc
            if time.monotonic() >= deadline:
                raise last_err
            time.sleep(0.4)


def main():
    ap = argparse.ArgumentParser(description="AC79 USB CDC-ACM bootloader flasher")
    ap.add_argument("--port", default="", help="Serial port (auto-discovered by VID 0x4C4A if omitted)")
    ap.add_argument("--touch-1200", action="store_true", help="Touch 1200 bps first to enter bootloader")
    sub = ap.add_subparsers(dest="action", required=True)

    sub.add_parser("info", help="Query bootloader info")

    p_dump = sub.add_parser("dump", help="Read flash to file")
    p_dump.add_argument("out", help="Output file path")
    p_dump.add_argument("--addr", type=lambda s: int(s, 0), default=0)
    p_dump.add_argument("--len", type=lambda s: int(s, 0), default=0)

    p_flash = sub.add_parser("flash", help="Write file to flash (4 KiB differential by default)")
    p_flash.add_argument("image", help="Input binary file")
    p_flash.add_argument("--addr", type=lambda s: int(s, 0), default=BOOT_PROTECT_END)
    p_flash.add_argument("--no-diff", action="store_true", help="Erase and write all sectors unconditionally")
    p_flash.add_argument("--no-reboot", action="store_true", help="Stay in bootloader after flashing")
    p_flash.add_argument("--direct-boot", action="store_true",
                         help="Boot newly flashed app directly without chip reset (keeps PC0 steady)")
    p_flash.add_argument("--allow-boot-write", action="store_true",
                         help="Allow erasing/writing protected boot area (< 0x6000)")

    p_reboot = sub.add_parser("reboot", help="Reboot into application")
    p_reboot.add_argument("--direct-boot", action="store_true",
                          help="Jump to app directly without soft-resetting chip")
    sub.add_parser("maskrom", help="Reboot into MaskROM USB download mode (PC0 latched)")

    args = ap.parse_args()
    active_port = args.port.strip()
    if not active_port:
        candidates = list_candidate_ports(prefer_bootloader=not args.touch_1200)
        if not candidates:
            sys.exit("No AC79 USB CDC serial port found (pass --port explicitly or check USB connection)")
        active_port = candidates[0]

    if args.touch_1200:
        print(f"Touching {active_port} at 1200 bps...")
        active_port = touch_1200(active_port)

    with open_serial_retry(active_port, baudrate=115200, timeout=0.2) as ser:
        ser.reset_input_buffer()
        reason, cap, key, sec = get_info(ser)
        print(f"Connected: AC79 CDC BL | flash={cap // 1024} KiB | chip_key=0x{key:04x} | "
              f"reason={REASON_NAMES.get(reason, str(reason))}")

        if args.action == "info":
            return

        if args.action == "reboot":
            rflags = FLAG_DIRECT_BOOT if args.direct_boot else 0
            send_cmd(ser, CMD_REBOOT_APP, flags=rflags)
            print("Direct-booting app..." if args.direct_boot else "Rebooting into app...")
            wait_port_disappear(active_port, timeout=2.5)
            return

        if args.action == "maskrom":
            send_cmd(ser, CMD_REBOOT_ROM)
            print("Rebooting into MaskROM (PC0 latched)...")
            wait_port_disappear(active_port, timeout=2.5)
            return

        if args.action == "dump":
            total = args.len if args.len > 0 else (cap - args.addr)
            out = bytearray()
            t0 = time.monotonic()
            for off in range(0, total, 4096):
                n = min(4096, total - off)
                chunk = send_cmd(ser, CMD_READ_FLASH, struct.pack("<II", args.addr + off, n))
                out.extend(chunk)
                sys.stdout.write(f"\rRead {len(out)}/{total} bytes...")
                sys.stdout.flush()
            with open(args.out, "wb") as f:
                f.write(out)
            dt = max(time.monotonic() - t0, 1e-3)
            print(f"\nSaved {len(out)} bytes to {args.out} ({len(out) / 1024 / dt:.1f} KiB/s)")
            return

        if args.action == "flash":
            if args.addr & 4095:
                sys.exit("--addr must be 4 KiB aligned")
            if args.addr < BOOT_PROTECT_END and not args.allow_boot_write:
                sys.exit(f"refusing to write protected boot area 0x{args.addr:04x} (< 0x{BOOT_PROTECT_END:04x}); pass --allow-boot-write to override")
            data = open(args.image, "rb").read()
            if not data:
                sys.exit("empty image")
            pad = (-len(data)) & 4095
            if pad:
                data += b"\xff" * pad
            n_sectors = len(data) // 4096
            if args.addr + len(data) > cap:
                sys.exit("image exceeds flash capacity")

            t0 = time.monotonic()
            remote_crcs = []
            if not args.no_diff:
                for s in range(0, n_sectors, 256):
                    cnt = min(256, n_sectors - s)
                    pay = send_cmd(ser, CMD_CRC_SECTORS, struct.pack("<IH", args.addr + s * 4096, cnt))
                    remote_crcs.extend(struct.unpack(f"<{cnt}H", pay))

            written = 0
            skipped = 0
            for s in range(n_sectors):
                s_addr = args.addr + s * 4096
                s_data = data[s * 4096:(s + 1) * 4096]
                local_crc = crc16_ccitt(s_data)
                if not args.no_diff and remote_crcs[s] == local_crc:
                    skipped += 1
                    continue
                wflags = FLAG_ALLOW_BOOT_WRITE if (args.allow_boot_write and s_addr < BOOT_PROTECT_END) else 0
                send_cmd(ser, CMD_ERASE_SECTOR, struct.pack("<I", s_addr), flags=wflags)
                send_cmd(ser, CMD_WRITE_FLASH, struct.pack("<I", s_addr) + s_data, flags=wflags)
                # Verify written sector CRC
                v_pay = send_cmd(ser, CMD_CRC_SECTORS, struct.pack("<IH", s_addr, 1))
                v_crc = struct.unpack("<H", v_pay)[0]
                if v_crc != local_crc:
                    raise RuntimeError(f"verify failed at 0x{s_addr:06x}: got 0x{v_crc:04x}, expected 0x{local_crc:04x}")
                written += 1
                sys.stdout.write(f"\rFlashing: {written} written, {skipped} skipped / {n_sectors} sectors")
                sys.stdout.flush()

            dt = max(time.monotonic() - t0, 1e-3)
            print(f"\nDone in {dt:.2f}s: {written} sectors written, {skipped} skipped.")
            if not args.no_reboot:
                rflags = FLAG_DIRECT_BOOT if args.direct_boot else 0
                send_cmd(ser, CMD_REBOOT_APP, flags=rflags)
                print("Direct-booting app..." if args.direct_boot else "Rebooting into app...")
                wait_port_disappear(active_port, timeout=2.5)


if __name__ == "__main__":
    main()
