"""Windows 单次电量诊断。只查询本机已核对的 G9 Pro 和 UltralightX 厂商 HID 集合。"""

import ctypes as c
from ctypes import wintypes as w
from contextlib import contextmanager
from datetime import datetime
from time import monotonic


# Hardware identification includes the USB revision seen during the experiment.
# Values: product, VID, PID, bcdDevice, usage page, usage, input/output/feature sizes.
ULX = ("UltralightX dongle", 0x361D, 0x0100, 0x0303, 0xFF00, 1, 64, 64, 0)
G9 = ("MCHOSE G9 Pro", 0x291D, 0x385D, 0x0007, 0xFF90, 1, 64, 64, 0)


class Attributes(c.Structure):
    _fields_ = [("size", w.DWORD), ("vid", w.USHORT), ("pid", w.USHORT),
                ("version", w.USHORT)]


class Overlapped(c.Structure):
    _fields_ = [("internal", c.c_size_t), ("high", c.c_size_t),
                ("offset", w.DWORD), ("offset_high", w.DWORD), ("event", w.HANDLE)]


def bind(dll, name, ret, *args):
    func = getattr(dll, name)
    func.restype, func.argtypes = ret, list(args)
    return func


k = c.WinDLL("kernel32", use_last_error=True)
hid = c.WinDLL("hid", use_last_error=True)
cm = c.WinDLL("cfgmgr32", use_last_error=True)
ptr, dword = c.c_void_p, w.DWORD
open_file = bind(k, "CreateFileW", w.HANDLE, w.LPCWSTR, dword, dword, ptr, dword, dword, ptr)
close = bind(k, "CloseHandle", w.BOOL, w.HANDLE)
event = bind(k, "CreateEventW", w.HANDLE, ptr, w.BOOL, w.BOOL, w.LPCWSTR)
wait = bind(k, "WaitForSingleObject", dword, w.HANDLE, dword)
cancel = bind(k, "CancelIoEx", w.BOOL, w.HANDLE, ptr)
result = bind(k, "GetOverlappedResult", w.BOOL, w.HANDLE, ptr, ptr, w.BOOL)
read = bind(k, "ReadFile", w.BOOL, w.HANDLE, ptr, dword, ptr, ptr)
write = bind(k, "WriteFile", w.BOOL, w.HANDLE, ptr, dword, ptr, ptr)
attributes = bind(hid, "HidD_GetAttributes", c.c_ubyte, w.HANDLE, ptr)
product = bind(hid, "HidD_GetProductString", c.c_ubyte, w.HANDLE, ptr, dword)
preparse = bind(hid, "HidD_GetPreparsedData", c.c_ubyte, w.HANDLE, ptr)
free = bind(hid, "HidD_FreePreparsedData", c.c_ubyte, ptr)
get_caps = bind(hid, "HidP_GetCaps", w.LONG, ptr, ptr)


def hid_paths():
    guid = (dword * 4)()
    hid.HidD_GetHidGuid(c.byref(guid))
    length = dword()
    if cm.CM_Get_Device_Interface_List_SizeW(c.byref(length), c.byref(guid), None, 0):
        raise OSError("无法读取 HID 接口数量")
    data = c.create_unicode_buffer(length.value)
    if cm.CM_Get_Device_Interface_ListW(c.byref(guid), None, data, length, 0):
        raise OSError("设备列表有变动，请重试")
    return data[:].split("\0")


@contextmanager
def handle(path, query=False):
    # Shared access. During discovery no input/output access is requested.
    h = open_file(path, 0xC0000000 if query else 0, 3, None, 3, 0x40000000, None)
    if h == ptr(-1).value:
        raise c.WinError(c.get_last_error())
    try:
        yield h
    finally:
        close(h)


def identify(h):
    a, name, data = Attributes(c.sizeof(Attributes)), c.create_unicode_buffer(128), ptr()
    caps = (w.USHORT * 32)()  # HIDP_CAPS starts with usage, page, and the three lengths.
    if not attributes(h, c.byref(a)) or not product(h, name, c.sizeof(name)):
        return None
    if not preparse(h, c.byref(data)):
        return None
    try:
        if get_caps(data, caps) == 0x110000:  # HIDP_STATUS_SUCCESS
            return (name.value, a.vid, a.pid, a.version, caps[1], caps[0], *caps[2:5])
    finally:
        free(data)


def transfer(h, timeout_ms, request=None):
    """One 64-byte overlapped transfer. Cancel only this operation on timeout."""
    buf = c.create_string_buffer(request or b"", 64)
    n, ov = dword(), Overlapped()
    ov.event = event(None, True, False, None)
    if not ov.event:
        raise c.WinError(c.get_last_error())
    try:
        io = read if request is None else write
        if not io(h, buf, len(buf), c.byref(n), c.byref(ov)):
            err = c.get_last_error()
            if err != 997:  # ERROR_IO_PENDING
                raise c.WinError(err)
            if wait(ov.event, timeout_ms) != 0:
                cancel(h, c.byref(ov))
                result(h, c.byref(ov), c.byref(n), True)
                raise TimeoutError("未及时收到回复")
            if not result(h, c.byref(ov), c.byref(n), False):
                raise c.WinError(c.get_last_error())
        if n.value != len(buf):
            raise OSError("报告长度异常")
        return buf.raw
    finally:
        close(ov.event)


def exchange(h, request, prefixes):
    transfer(h, 500, request)
    end = monotonic() + 0.9
    while (left := end - monotonic()) > 0:
        reply = transfer(h, max(1, int(left * 1000)))
        if reply.startswith(prefixes):
            return reply
        if request[0] == 4 and reply.startswith(b"\x05\x03\x24\x01\x00"):
            raise ConnectionAbortedError("查询途中鼠标断开，已丢弃本次读数")
    raise TimeoutError("未收到匹配的状态报告")


def ulx_percent(mv):
    """XPanel ULX 分段校准。以整数计算并四舍五入。"""
    curve = [(3000, 2), (3620, 50), (3660, 100), (3740, 250),
             (3880, 500), (4170, 750), (4380, 1000)]  # mV, tenths of a percent
    if not curve[0][0] <= mv <= 4500:
        return None
    if mv >= curve[-1][0]:
        return 100
    for (lo, a), (hi, b) in zip(curve, curve[1:]):
        if lo <= mv <= hi:
            total = a * (hi - mv) + b * (mv - lo)
            return (total + 5 * (hi - lo)) // (10 * (hi - lo))
    return None


def mouse(h):
    link = exchange(h, b"\x04\x02\xa4\x00", b"\x05\x03\x24\x01")[4]
    if link != 1:
        return "无线链路未连接，可能休眠" if link == 0 else "连接状态未知"
    voltage = exchange(h, b"\x04\x02\x85\x00", b"\x05\x04\x05\x02")
    mv = int.from_bytes(voltage[4:6], "little")
    charging = exchange(h, b"\x04\x02\xa5\x00", b"\x05\x03\x25\x01")[4]
    if charging == 1:
        return "充电中"
    if charging != 0:
        return "充电状态未知"
    level = ulx_percent(mv)
    if level is None:
        return "电压超出校准范围"
    return f"{level}%（{mv} mV，电压估算），在线，未充电"


def headset(h):
    packet = exchange(h, b"\x55\x65\x01", (b"\x55\x65", b"\x55\x0a"))
    level, mode = packet[2:4]
    if packet[1] == 0x0A or mode == 0x1A:
        return "离线或休眠"
    if mode == 2 and 0 < level <= 100:
        return f"{level}%（设备上报），电池供电"
    if mode == 3:
        return "可能在充电，百分比待核实"
    return f"电量未确认（状态 0x{mode:02X}）"


def inspect(paths, model, reader):
    prefix = f"#vid_{model[1]:04x}&pid_{model[2]:04x}&"
    candidates = []
    for path in paths:
        if prefix not in path.lower():
            continue
        with handle(path) as h:
            if identify(h) == model:
                candidates.append(path)
    if len(candidates) != 1:
        return "未找到匹配的接口或版本" if not candidates else "匹配到多个接口，跳过"
    with handle(candidates[0], query=True) as h:
        if identify(h) != model:
            return "设备已变动，跳过"
        return reader(h)


def main():
    try:
        paths = hid_paths()
    except OSError as exc:
        raise SystemExit(str(exc))
    for label, model, reader in (("Finalmouse UltralightX", ULX, mouse),
                                 ("MCHOSE G9 Pro", G9, headset)):
        try:
            value = inspect(paths, model, reader)
        except OSError as exc:
            value = f"读取失败（{exc}）"
        print(f"{datetime.now():%H:%M:%S}  {label}  {value}")


if __name__ == "__main__":
    main()
