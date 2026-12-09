from scsiio.common import SCSIDevBase, SCSIException
import ctypes
import os
import struct
import threading
import time

# Pure Python ctypes binding to macOS IOKit / CoreFoundation USB Bulk-Only Transport (BOT).
# Zero libusb, zero pyusb, zero compiled native extensions.

_iokit = ctypes.CDLL("/System/Library/Frameworks/IOKit.framework/IOKit")
_cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")

# ---- CoreFoundation types & helpers ----

c_void_p = ctypes.c_void_p
c_uint8 = ctypes.c_uint8
c_uint16 = ctypes.c_uint16
c_uint32 = ctypes.c_uint32
c_int32 = ctypes.c_int32
c_int64 = ctypes.c_int64

kCFStringEncodingUTF8 = 0x08000100
kCFNumberSInt64Type = 4

_cf.CFRelease.argtypes = [c_void_p]
_cf.CFRelease.restype = None

_cf.CFGetTypeID.argtypes = [c_void_p]
_cf.CFGetTypeID.restype = ctypes.c_ulong

_cf.CFNumberGetTypeID.argtypes = []
_cf.CFNumberGetTypeID.restype = ctypes.c_ulong

_cf.CFNumberGetValue.argtypes = [c_void_p, ctypes.c_long, c_void_p]
_cf.CFNumberGetValue.restype = ctypes.c_bool

_cf.CFStringCreateWithCString.argtypes = [c_void_p, ctypes.c_char_p, c_uint32]
_cf.CFStringCreateWithCString.restype = c_void_p

class CFUUIDBytes(ctypes.Structure):
    _fields_ = [(f"byte{i}", c_uint8) for i in range(16)]


_cf.CFUUIDCreateFromUUIDBytes.argtypes = [c_void_p, CFUUIDBytes]
_cf.CFUUIDCreateFromUUIDBytes.restype = c_void_p


def _make_uuid_bytes(hex_bytes):
    return CFUUIDBytes(*hex_bytes)


def _make_cfuuid(hex_bytes):
    return _cf.CFUUIDCreateFromUUIDBytes(None, _make_uuid_bytes(hex_bytes))


def _cfstr(s: str):
    return _cf.CFStringCreateWithCString(None, s.encode("utf-8"), kCFStringEncodingUTF8)


# ---- IOKit types & functions ----

_iokit.IOServiceMatching.argtypes = [ctypes.c_char_p]
_iokit.IOServiceMatching.restype = c_void_p

_iokit.IOServiceGetMatchingServices.argtypes = [c_uint32, c_void_p, ctypes.POINTER(c_uint32)]
_iokit.IOServiceGetMatchingServices.restype = c_int32

_iokit.IOIteratorNext.argtypes = [c_uint32]
_iokit.IOIteratorNext.restype = c_uint32

_iokit.IOObjectRelease.argtypes = [c_uint32]
_iokit.IOObjectRelease.restype = c_int32

_iokit.IORegistryEntryCreateCFProperty.argtypes = [c_uint32, c_void_p, c_void_p, c_uint32]
_iokit.IORegistryEntryCreateCFProperty.restype = c_void_p

_iokit.IOCreatePlugInInterfaceForService.argtypes = [
    c_uint32,
    c_void_p,
    c_void_p,
    ctypes.POINTER(c_void_p),
    ctypes.POINTER(c_int32),
]
_iokit.IOCreatePlugInInterfaceForService.restype = c_int32

# ---- Verified Apple macOS SDK UUIDs & constants ----

_UUID_USB_DEV_USERCLIENT = (
    0x9D, 0xC7, 0xB7, 0x80, 0x9E, 0xC0, 0x11, 0xD4,
    0xA5, 0x4F, 0x00, 0x0A, 0x27, 0x05, 0x28, 0x61,
)
_UUID_USB_INTF_USERCLIENT = (
    0x2D, 0x97, 0x86, 0xC6, 0x9E, 0xF3, 0x11, 0xD4,
    0xAD, 0x51, 0x00, 0x0A, 0x27, 0x05, 0x28, 0x61,
)
_UUID_IOCFPLUGIN = (
    0xC2, 0x44, 0xE8, 0x58, 0x10, 0x9C, 0x11, 0xD4,
    0x91, 0xD4, 0x00, 0x50, 0xE4, 0xC6, 0x42, 0x6F,
)
_UUID_USB_DEV_IF300 = (
    0x39, 0x61, 0x04, 0xF7, 0x94, 0x3D, 0x48, 0x93,
    0x90, 0xF1, 0x69, 0xBD, 0x6C, 0xF5, 0xC2, 0xEB,
)
_UUID_USB_INTF_IF300 = (
    0xBC, 0xEA, 0xAD, 0xDC, 0x88, 0x4D, 0x4F, 0x27,
    0x83, 0x40, 0x36, 0xD6, 0x9F, 0xAB, 0x90, 0xF6,
)

kIOReturnSuccess = 0
kIOReturnNotPrivileged = 0xE00002C1
kIOUSBPipeStalled = 0xE000404F
kUSBReEnumerateCaptureDeviceMask = 0x40000000
kIOUSBFindInterfaceDontCare = 0xFFFF
kUSBBulk = 2
kUSBIn = 1
kUSBOut = 0

JL_USB_VID = 0x4C4A
BOT_CBW_SIGNATURE = 0x43425355  # "USBC"
BOT_CSW_SIGNATURE = 0x53425355  # "USBS"


class IOUSBFindInterfaceRequest(ctypes.Structure):
    _fields_ = [
        ("bInterfaceClass", c_uint16),
        ("bInterfaceSubClass", c_uint16),
        ("bInterfaceProtocol", c_uint16),
        ("bAlternateSetting", c_uint16),
    ]


# ---- COM vtable caller helper (verified 64-bit slots from macOS SDK) ----

def _vcall(iface_ptr, slot, restype, argtypes, *args):
    vtbl_ptr = ctypes.cast(iface_ptr, ctypes.POINTER(c_void_p)).contents.value
    fn_addr = ctypes.cast(vtbl_ptr + slot * ctypes.sizeof(c_void_p), ctypes.POINTER(c_void_p)).contents.value
    fn_type = ctypes.CFUNCTYPE(restype, c_void_p, *argtypes)
    return fn_type(fn_addr)(iface_ptr, *args)


# IOCFPlugInInterface slots
_SLOT_QUERY_INTERFACE = 1
_SLOT_RELEASE = 3

# IOUSBDeviceInterface300 slots
_DEV_OPEN = 8
_DEV_CLOSE = 9
_DEV_GET_CFG_DESC_PTR = 21
_DEV_SET_CONFIGURATION = 23
_DEV_CREATE_INTF_ITER = 28
_DEV_OPEN_SEIZE = 29
_DEV_REENUMERATE = 37

# IOUSBInterfaceInterface300 slots
_INTF_OPEN = 8
_INTF_CLOSE = 9
_INTF_GET_NUM_ENDPOINTS = 19
_INTF_GET_PIPE_PROPERTIES = 26
_INTF_READ_PIPE_TO = 39
_INTF_WRITE_PIPE_TO = 40
_INTF_OPEN_SEIZE = 44
_INTF_CLEAR_PIPE_STALL_BOTH = 45


def _get_u32_prop(svc, name: str):
    key = _cfstr(name)
    try:
        ref = _iokit.IORegistryEntryCreateCFProperty(svc, key, None, 0)
    finally:
        _cf.CFRelease(key)
    if not ref:
        return None
    try:
        if _cf.CFGetTypeID(ref) != _cf.CFNumberGetTypeID():
            return None
        val = c_int64(0)
        if not _cf.CFNumberGetValue(ref, kCFNumberSInt64Type, ctypes.byref(val)):
            return None
        return val.value & 0xFFFFFFFF
    finally:
        _cf.CFRelease(ref)


def _query_plugin_interface(svc, plugin_uuid_bytes, target_uuid_bytes, kr_out=None):
    cf_plugin = _make_cfuuid(plugin_uuid_bytes)
    cf_iocf = _make_cfuuid(_UUID_IOCFPLUGIN)
    plug = c_void_p(0)
    score = c_int32(0)
    try:
        kr = _iokit.IOCreatePlugInInterfaceForService(
            svc, cf_plugin, cf_iocf, ctypes.byref(plug), ctypes.byref(score)
        )
    finally:
        _cf.CFRelease(cf_plugin)
        _cf.CFRelease(cf_iocf)
    if kr_out is not None:
        kr_out[0] = kr & 0xFFFFFFFF
    if kr != kIOReturnSuccess or not plug.value:
        return None

    out_if = c_void_p(0)
    hr = _vcall(
        plug.value,
        _SLOT_QUERY_INTERFACE,
        c_int32,
        [CFUUIDBytes, ctypes.POINTER(c_void_p)],
        _make_uuid_bytes(target_uuid_bytes),
        ctypes.byref(out_if),
    )
    _vcall(plug.value, _SLOT_RELEASE, c_uint32, [])
    if hr != 0 or not out_if.value:
        if kr_out is not None:
            kr_out[0] = hr & 0xFFFFFFFF
        return None
    return out_if.value


def _iter_jl_usb_services(want_vid=JL_USB_VID):
    match = _iokit.IOServiceMatching(b"IOUSBDevice")
    if not match:
        return []
    it = c_uint32(0)
    kr = _iokit.IOServiceGetMatchingServices(0, match, ctypes.byref(it))
    if kr != kIOReturnSuccess:
        return []
    results = []
    try:
        while True:
            svc = _iokit.IOIteratorNext(it.value)
            if not svc:
                break
            vid = _get_u32_prop(svc, "idVendor")
            if vid is not None and (want_vid == 0 or vid == want_vid):
                pid = _get_u32_prop(svc, "idProduct") or 0
                loc = _get_u32_prop(svc, "locationID") or 0
                results.append((svc, vid, pid, loc))
            else:
                _iokit.IOObjectRelease(svc)
    finally:
        _iokit.IOObjectRelease(it.value)
    return results


def _parse_usb_path(path):
    """Parse 'usb:VID:PID[:LOC]' or 'usb:0xLOC' into (vid, pid, loc)."""
    if not path:
        return JL_USB_VID, 0, 0
    if not path.startswith("usb:"):
        raise ValueError(f"Unsupported macOS USB path '{path}' (use usb:4c4a:8057 or usb:0x<loc>)")
    parts = path[4:].split(":")
    if len(parts) == 1:
        return JL_USB_VID, 0, int(parts[0], 0)
    if len(parts) == 2:
        return int(parts[0], 16), int(parts[1], 16), 0
    if len(parts) == 3:
        return int(parts[0], 16), int(parts[1], 16), int(parts[2], 0)
    raise ValueError(f"Invalid macOS USB path '{path}' (use usb:VID:PID[:0xLOC] or usb:0xLOC)")


def list_jl_usb_devices():
    """Return list of 'usb:<vid>:<pid>:0x<locationID>' paths for attached JieLi USB devices."""
    paths = []
    for svc, vid, pid, loc in _iter_jl_usb_services():
        paths.append(f"usb:{vid:04x}:{pid:04x}:0x{loc:08x}")
        _iokit.IOObjectRelease(svc)
    return paths


def _find_jl_service(want_loc=0, want_pid=0, want_vid=JL_USB_VID):
    found = None
    for svc, vid, pid, loc in _iter_jl_usb_services(want_vid=want_vid):
        if found is None and (want_loc == 0 or loc == want_loc) and (want_pid == 0 or pid == want_pid):
            found = (svc, vid, pid, loc)
        else:
            _iokit.IOObjectRelease(svc)
    return found


class SCSIDev(SCSIDevBase):
    """
    Native macOS IOKit USB Bulk-Only Transport (BOT) SCSI device via pure Python ctypes.
    """

    def __init__(self, path=None):
        self.dev_if = None
        self.intf_if = None
        self.pipe_in = 0
        self.pipe_out = 0
        self.tag = 1
        self._captured = False
        self._io_lock = threading.Lock()
        self._last_io = 0.0
        self._ka_stop = None
        self._ka_thread = None
        super().__init__(path)

    def _start_keepalive(self):
        # Mimic Windows USBSTOR periodic TEST UNIT READY polling so loaded
        # secondary loaders (e.g. wl82loader.bin) keep their P33 WDT fed.
        self._stop_keepalive()
        self._last_io = time.monotonic()
        stop_ev = threading.Event()
        self._ka_stop = stop_ev

        def _loop():
            while not stop_ev.wait(0.5):
                if not self.is_open or not self.intf_if:
                    break
                if time.monotonic() - self._last_io < 1.0:
                    continue
                if not self._io_lock.acquire(blocking=False):
                    continue
                try:
                    if self.is_open and self.intf_if and (time.monotonic() - self._last_io >= 1.0):
                        self._execute_locked(b"\x00\x00\x00\x00\x00\x00", None, None, 32, False)
                except Exception:
                    pass
                finally:
                    self._io_lock.release()

        t = threading.Thread(target=_loop, name="jl-macos-tur-keepalive", daemon=True)
        self._ka_thread = t
        t.start()

    def _stop_keepalive(self):
        if self._ka_stop is not None:
            self._ka_stop.set()
            self._ka_stop = None
        if self._ka_thread is not None:
            self._ka_thread.join(timeout=1.0)
            self._ka_thread = None

    def _claim_msc_interface(self):
        """Returns (claimed: bool, found_msc: bool)."""
        req = IOUSBFindInterfaceRequest(
            0x08,  # USB Mass Storage
            kIOUSBFindInterfaceDontCare,
            0x50,  # Bulk-Only Transport
            kIOUSBFindInterfaceDontCare,
        )
        it = c_uint32(0)
        kr = _vcall(
            self.dev_if,
            _DEV_CREATE_INTF_ITER,
            c_uint32,
            [ctypes.POINTER(IOUSBFindInterfaceRequest), ctypes.POINTER(c_uint32)],
            ctypes.byref(req),
            ctypes.byref(it),
        )
        if kr != kIOReturnSuccess:
            return False, False

        claimed = False
        found_msc = False
        try:
            while True:
                intf_svc = _iokit.IOIteratorNext(it.value)
                if not intf_svc:
                    break
                found_msc = True
                intf = _query_plugin_interface(intf_svc, _UUID_USB_INTF_USERCLIENT, _UUID_USB_INTF_IF300)
                _iokit.IOObjectRelease(intf_svc)
                if not intf:
                    continue

                okr = _vcall(intf, _INTF_OPEN_SEIZE, c_uint32, [])
                if okr != kIOReturnSuccess:
                    okr = _vcall(intf, _INTF_OPEN, c_uint32, [])
                if okr != kIOReturnSuccess:
                    _vcall(intf, _SLOT_RELEASE, c_uint32, [])
                    continue

                num_ep = c_uint8(0)
                _vcall(intf, _INTF_GET_NUM_ENDPOINTS, c_uint32, [ctypes.POINTER(c_uint8)], ctypes.byref(num_ep))
                p_in = 0
                p_out = 0
                for ep in range(1, num_ep.value + 1):
                    direction = c_uint8(0)
                    number = c_uint8(0)
                    xfer = c_uint8(0)
                    max_pkt = c_uint16(0)
                    interval = c_uint8(0)
                    pr = _vcall(
                        intf,
                        _INTF_GET_PIPE_PROPERTIES,
                        c_uint32,
                        [
                            c_uint8,
                            ctypes.POINTER(c_uint8),
                            ctypes.POINTER(c_uint8),
                            ctypes.POINTER(c_uint8),
                            ctypes.POINTER(c_uint16),
                            ctypes.POINTER(c_uint8),
                        ],
                        ep,
                        ctypes.byref(direction),
                        ctypes.byref(number),
                        ctypes.byref(xfer),
                        ctypes.byref(max_pkt),
                        ctypes.byref(interval),
                    )
                    if pr == kIOReturnSuccess and xfer.value == kUSBBulk:
                        if direction.value == kUSBIn and p_in == 0:
                            p_in = ep
                        elif direction.value == kUSBOut and p_out == 0:
                            p_out = ep

                if p_in and p_out:
                    self.intf_if = intf
                    self.pipe_in = p_in
                    self.pipe_out = p_out
                    claimed = True
                    break

                _vcall(intf, _INTF_CLOSE, c_uint32, [])
                _vcall(intf, _SLOT_RELEASE, c_uint32, [])
        finally:
            _iokit.IOObjectRelease(it.value)
        return claimed, found_msc

    def open(self, path=None):
        if path is not None:
            self.path = path
        want_vid, want_pid, want_loc = _parse_usb_path(self.path)

        found = _find_jl_service(want_loc=want_loc, want_pid=want_pid, want_vid=want_vid)
        if found is None:
            raise FileNotFoundError(f"No JieLi USB device found for {self.path or 'auto'}")

        svc, _vid, pid, loc = found
        kr_box = [0]
        dev_if = _query_plugin_interface(svc, _UUID_USB_DEV_USERCLIENT, _UUID_USB_DEV_IF300, kr_box)
        _iokit.IOObjectRelease(svc)
        if not dev_if:
            if os.geteuid() != 0:
                raise PermissionError(
                    f"Cannot open JieLi USB device 4C4A:{pid:04X} (kr=0x{kr_box[0]:08x}); re-run with sudo."
                )
            raise SCSIException(f"Failed to query IOUSBDeviceInterface300 for 4C4A:{pid:04X} (kr=0x{kr_box[0]:08x})")

        self.dev_if = dev_if
        okr = _vcall(self.dev_if, _DEV_OPEN_SEIZE, c_uint32, [])
        if okr != kIOReturnSuccess:
            okr = _vcall(self.dev_if, _DEV_OPEN, c_uint32, [])

        claimed, found_msc = self._claim_msc_interface()
        if okr == kIOReturnSuccess and claimed:
            self.is_open = True
            self._start_keepalive()
            return

        if not found_msc:
            # If the device was previously captured and left unconfigured, try setting config 0 first
            # only when we already hold the device handle cleanly.
            if okr == kIOReturnSuccess:
                cfg_ptr = c_void_p(0)
                if _vcall(
                    self.dev_if,
                    _DEV_GET_CFG_DESC_PTR,
                    c_uint32,
                    [c_uint8, ctypes.POINTER(c_void_p)],
                    0,
                    ctypes.byref(cfg_ptr),
                ) == kIOReturnSuccess and cfg_ptr.value:
                    # Only configure if this device has no interfaces yet (unconfigured captured state).
                    any_req = IOUSBFindInterfaceRequest(
                        kIOUSBFindInterfaceDontCare,
                        kIOUSBFindInterfaceDontCare,
                        kIOUSBFindInterfaceDontCare,
                        kIOUSBFindInterfaceDontCare,
                    )
                    any_it = c_uint32(0)
                    has_any_intf = False
                    if _vcall(
                        self.dev_if,
                        _DEV_CREATE_INTF_ITER,
                        c_uint32,
                        [ctypes.POINTER(IOUSBFindInterfaceRequest), ctypes.POINTER(c_uint32)],
                        ctypes.byref(any_req),
                        ctypes.byref(any_it),
                    ) == kIOReturnSuccess:
                        first_svc = _iokit.IOIteratorNext(any_it.value)
                        if first_svc:
                            has_any_intf = True
                            _iokit.IOObjectRelease(first_svc)
                        _iokit.IOObjectRelease(any_it.value)
                    if not has_any_intf:
                        cfg_val = ctypes.c_uint8.from_address(cfg_ptr.value + 5).value
                        _vcall(self.dev_if, _DEV_SET_CONFIGURATION, c_uint32, [c_uint8], cfg_val)
                        time.sleep(0.03)
                        claimed, found_msc = self._claim_msc_interface()
                        if claimed:
                            self.is_open = True
                            self._start_keepalive()
                            return
                _vcall(self.dev_if, _DEV_CLOSE, c_uint32, [])
            _vcall(self.dev_if, _SLOT_RELEASE, c_uint32, [])
            self.dev_if = None
            raise SCSIException(f"JieLi USB device 4C4A:{pid:04X} has no Mass Storage (BOT) interface")

        # Never call USBDeviceReEnumerate as non-root: it can reset/disturb the USB device
        # without being allowed to capture it.
        if os.geteuid() != 0:
            if self.intf_if:
                _vcall(self.intf_if, _INTF_CLOSE, c_uint32, [])
                _vcall(self.intf_if, _SLOT_RELEASE, c_uint32, [])
                self.intf_if = None
            if okr == kIOReturnSuccess:
                _vcall(self.dev_if, _DEV_CLOSE, c_uint32, [])
            _vcall(self.dev_if, _SLOT_RELEASE, c_uint32, [])
            self.dev_if = None
            raise PermissionError(
                f"Kernel driver owns JieLi USB device 4C4A:{pid:04X}; re-run with sudo to detach it."
            )

        # Detach AppleUSBMassStorageDriver via capture re-enumeration (root only).
        if self.intf_if:
            _vcall(self.intf_if, _INTF_CLOSE, c_uint32, [])
            _vcall(self.intf_if, _SLOT_RELEASE, c_uint32, [])
            self.intf_if = None
        cap_kr = _vcall(self.dev_if, _DEV_REENUMERATE, c_uint32, [c_uint32], kUSBReEnumerateCaptureDeviceMask)
        if okr == kIOReturnSuccess:
            _vcall(self.dev_if, _DEV_CLOSE, c_uint32, [])
        _vcall(self.dev_if, _SLOT_RELEASE, c_uint32, [])
        self.dev_if = None

        if cap_kr != kIOReturnSuccess:
            if cap_kr == kIOReturnNotPrivileged:
                raise PermissionError(
                    f"Kernel driver owns JieLi USB device 4C4A:{pid:04X}; re-run with sudo to detach it."
                )
            raise SCSIException(f"USBDeviceReEnumerate(capture) failed: 0x{cap_kr:08x}")

        for _ in range(30):
            time.sleep(0.1)
            nfound = _find_jl_service(want_loc=loc, want_pid=pid)
            if nfound is None:
                continue
            nsvc, _, _, _ = nfound
            ndev = _query_plugin_interface(nsvc, _UUID_USB_DEV_USERCLIENT, _UUID_USB_DEV_IF300)
            _iokit.IOObjectRelease(nsvc)
            if not ndev:
                continue

            nokr = _vcall(ndev, _DEV_OPEN_SEIZE, c_uint32, [])
            if nokr != kIOReturnSuccess:
                nokr = _vcall(ndev, _DEV_OPEN, c_uint32, [])
            if nokr == kIOReturnSuccess:
                self.dev_if = ndev
                cfg_ptr = c_void_p(0)
                if _vcall(
                    self.dev_if,
                    _DEV_GET_CFG_DESC_PTR,
                    c_uint32,
                    [c_uint8, ctypes.POINTER(c_void_p)],
                    0,
                    ctypes.byref(cfg_ptr),
                ) == kIOReturnSuccess and cfg_ptr.value:
                    cfg_val = ctypes.c_uint8.from_address(cfg_ptr.value + 5).value
                    _vcall(self.dev_if, _DEV_SET_CONFIGURATION, c_uint32, [c_uint8], cfg_val)
                for _retry in range(5):
                    nclaimed, _ = self._claim_msc_interface()
                    if nclaimed:
                        self.is_open = True
                        self._start_keepalive()
                        return
                    time.sleep(0.03)
                _vcall(self.dev_if, _DEV_CLOSE, c_uint32, [])
            _vcall(ndev, _SLOT_RELEASE, c_uint32, [])
            self.dev_if = None

        raise SCSIException(f"Timed out waiting for captured JieLi USB device 4C4A:{pid:04X}")

    def close(self):
        self._stop_keepalive()
        with self._io_lock:
            if self.intf_if:
                _vcall(self.intf_if, _INTF_CLOSE, c_uint32, [])
                _vcall(self.intf_if, _SLOT_RELEASE, c_uint32, [])
                self.intf_if = None
            if self.dev_if:
                _vcall(self.dev_if, _DEV_CLOSE, c_uint32, [])
                _vcall(self.dev_if, _SLOT_RELEASE, c_uint32, [])
                self.dev_if = None
            self.is_open = False

    def _write_pipe(self, pipe, data_bytes, timeout_ms):
        buf = ctypes.create_string_buffer(data_bytes, len(data_bytes))
        return _vcall(
            self.intf_if,
            _INTF_WRITE_PIPE_TO,
            c_uint32,
            [c_uint8, c_void_p, c_uint32, c_uint32, c_uint32],
            pipe,
            buf,
            len(data_bytes),
            timeout_ms,
            timeout_ms,
        )

    def _read_pipe(self, pipe, length, timeout_ms):
        buf = ctypes.create_string_buffer(length)
        got = c_uint32(length)
        kr = _vcall(
            self.intf_if,
            _INTF_READ_PIPE_TO,
            c_uint32,
            [c_uint8, c_void_p, ctypes.POINTER(c_uint32), c_uint32, c_uint32],
            pipe,
            buf,
            ctypes.byref(got),
            timeout_ms,
            timeout_ms,
        )
        return kr, buf.raw[: got.value]

    def _clear_stall(self, pipe):
        _vcall(self.intf_if, _INTF_CLEAR_PIPE_STALL_BOTH, c_uint32, [c_uint8], pipe)

    def execute(self, cdb, data_out, data_in, max_sense_len=32, return_sense_buffer=False):
        with self._io_lock:
            return self._execute_locked(cdb, data_out, data_in, max_sense_len, return_sense_buffer)

    def _execute_locked(self, cdb, data_out, data_in, max_sense_len=32, return_sense_buffer=False):
        if not self.is_open or not self.intf_if:
            raise SCSIException("Device is not open")
        self._last_io = time.monotonic()
        if data_out and data_in:
            raise NotImplementedError("Bidirectional I/O is not supported")

        cdb_bytes = bytes(cdb)
        timeout_ms = 60000 if (len(cdb_bytes) >= 2 and cdb_bytes[0] == 0xFB and cdb_bytes[1] == 0x02) else 15000
        tag = self.tag
        self.tag = ((self.tag + 1) & 0xFFFFFFFF) or 1

        if data_out is not None:
            xfer_len = len(data_out)
            flags = 0x00
        elif data_in is not None:
            xfer_len = len(data_in)
            flags = 0x80
        else:
            xfer_len = 0
            flags = 0x00
        if len(cdb_bytes) == 0 or len(cdb_bytes) > 16:
            raise ValueError("CDB length must be 1..16 bytes")
        cdb_padded = cdb_bytes + b"\x00" * (16 - len(cdb_bytes))

        cbw = struct.pack(
            "<IIIBBB16s",
            BOT_CBW_SIGNATURE,
            tag,
            xfer_len,
            flags,
            0,  # LUN 0
            len(cdb_bytes),
            cdb_padded,
        )
        kr = self._write_pipe(self.pipe_out, cbw, timeout_ms)
        if kr != kIOReturnSuccess:
            raise SCSIException(f"BOT CBW WritePipeTO failed: 0x{kr:08x}")

        if data_out is not None and xfer_len > 0:
            kr = self._write_pipe(self.pipe_out, bytes(data_out), timeout_ms)
            if kr == kIOUSBPipeStalled:
                self._clear_stall(self.pipe_out)
            elif kr != kIOReturnSuccess:
                raise SCSIException(f"BOT DATA-OUT failed: 0x{kr:08x}")
        elif data_in is not None and xfer_len > 0:
            kr, received = self._read_pipe(self.pipe_in, xfer_len, timeout_ms)
            if kr == kIOUSBPipeStalled:
                self._clear_stall(self.pipe_in)
            elif kr != kIOReturnSuccess:
                raise SCSIException(f"BOT DATA-IN failed: 0x{kr:08x}")
            else:
                n = min(len(received), len(data_in))
                data_in[:n] = received[:n]

        kr, csw = self._read_pipe(self.pipe_in, 13, timeout_ms)
        if kr == kIOUSBPipeStalled:
            self._clear_stall(self.pipe_in)
            kr, csw = self._read_pipe(self.pipe_in, 13, timeout_ms)
        if kr != kIOReturnSuccess or len(csw) != 13:
            raise SCSIException(f"BOT CSW ReadPipeTO failed: 0x{kr:08x} (len={len(csw)})")

        sig, rtag, resid, status = struct.unpack("<IIIB", csw)
        if sig != BOT_CSW_SIGNATURE or rtag != tag:
            raise SCSIException(f"BOT CSW mismatch: sig=0x{sig:08x} tag=0x{rtag:08x} (expect 0x{tag:08x})")
        if resid > xfer_len:
            raise SCSIException(f"BOT CSW residue {resid} exceeds transfer length {xfer_len}")
        if status != 0:
            raise SCSIException(f"SCSI command failed with BOT status 0x{status:02x}")

        if return_sense_buffer:
            return resid, b""
        return resid
