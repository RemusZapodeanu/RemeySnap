"""End-to-end test of QuickSnap.exe on the real desktop. Usage: python -E -P e2e.py <output folder>

Sends the real Ctrl+Alt+S hotkey, drives the overlay with window messages, checks screen pixels
and clipboard contents, measures latency (idle and with every core busy) and looks for leaks.
The clipboard is saved first and restored at the end.
"""
import ctypes
import os
import statistics
import struct
import subprocess
import sys
import time
from ctypes import wintypes

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from PIL import Image, ImageChops, ImageDraw, ImageGrab  # noqa: E402

from pattern import TILE_H, TILE_W, colour  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "QuickSnap.exe")

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi")
dwmapi = ctypes.WinDLL("dwmapi")
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))


def proto(dll, name, res, *args):
    f = getattr(dll, name)
    f.restype, f.argtypes = res, list(args)
    return f


H, U, B, P = wintypes.HANDLE, wintypes.UINT, wintypes.BOOL, ctypes.c_void_p
FindWindow = proto(user32, "FindWindowW", H, wintypes.LPCWSTR, wintypes.LPCWSTR)
IsVisible = proto(user32, "IsWindowVisible", B, H)
Post = proto(user32, "PostMessageW", B, H, U, wintypes.WPARAM, wintypes.LPARAM)
SendTimeout = proto(user32, "SendMessageTimeoutW", P, H, U, wintypes.WPARAM, wintypes.LPARAM, U, U, P)
Foreground = proto(user32, "GetForegroundWindow", H)
OpenClipboard = proto(user32, "OpenClipboard", B, H)
CloseClipboard = proto(user32, "CloseClipboard", B)
EmptyClipboard = proto(user32, "EmptyClipboard", B)
EnumFormats = proto(user32, "EnumClipboardFormats", U, U)
GetData = proto(user32, "GetClipboardData", H, U)
SetData = proto(user32, "SetClipboardData", H, U, H)
SequenceNumber = proto(user32, "GetClipboardSequenceNumber", wintypes.DWORD)
GuiResources = proto(user32, "GetGuiResources", wintypes.DWORD, H, wintypes.DWORD)
GlobalAlloc = proto(kernel32, "GlobalAlloc", H, U, ctypes.c_size_t)
GlobalLock = proto(kernel32, "GlobalLock", P, H)
GlobalUnlock = proto(kernel32, "GlobalUnlock", B, H)
GlobalSize = proto(kernel32, "GlobalSize", ctypes.c_size_t, H)

VX, VY, VW, VH = (user32.GetSystemMetrics(n) for n in (76, 77, 78, 79))
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)


class MONITORINFO(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("rc", wintypes.RECT), ("work", wintypes.RECT), ("flags", wintypes.DWORD)]


def monitors():
    found = []
    proc_type = ctypes.WINFUNCTYPE(B, H, H, ctypes.POINTER(wintypes.RECT), wintypes.LPARAM)

    def add(mon, dc, rect, data):
        info = MONITORINFO(size=ctypes.sizeof(MONITORINFO))
        user32.GetMonitorInfoW(H(mon), ctypes.byref(info))
        box = lambda r: (r.left - VX, r.top - VY, r.right - VX, r.bottom - VY)
        found.append((box(info.rc), box(info.work), bool(info.flags & 1)))
        return True

    user32.EnumDisplayMonitors(None, None, proc_type(add), 0)
    return sorted(found, key=lambda m: not m[2])  # primary first


MONS = monitors()
PATTERN = Image.new("RGB", (VW, VH))
_draw = ImageDraw.Draw(PATTERN)
for i in range(VW // TILE_W + 1):
    for j in range(VH // TILE_H + 1):
        _draw.rectangle((i * TILE_W, j * TILE_H, (i + 1) * TILE_W - 1, (j + 1) * TILE_H - 1), fill=colour(i, j))
ON_SCREEN = Image.new("L", (VW, VH), 0)
for rc, _, _ in MONS:
    ON_SCREEN.paste(255, rc)
DIMMED = PATTERN.point(lambda v: (v >> 1) + (v >> 4))


def watermark_box(work):
    return (work[2] - 220, work[3] - 50, work[2], work[3])


def expected_overlay(sel=None):
    img = DIMMED.copy()
    if sel:
        ImageDraw.Draw(img).rectangle((sel[0] - 2, sel[1] - 2, sel[2] + 1, sel[3] + 1), fill=(0, 174, 255))
        img.paste(PATTERN.crop(sel), sel[:2])
    return img


def screen_diff(actual, expected, ignore_watermark=True):
    """Bounding box of on-screen pixels that differ, or None."""
    diff = ImageChops.difference(actual, expected)
    mask = ON_SCREEN.copy()
    if ignore_watermark:
        for _, work, _ in MONS:
            mask.paste(0, watermark_box(work))
    black = Image.new("RGB", diff.size)
    return Image.composite(diff, black, mask).getbbox()


def grab():
    return ImageGrab.grab(all_screens=True).convert("RGB")


def wait_for(cond, timeout=3.0):
    end = time.perf_counter() + timeout
    while time.perf_counter() < end:
        if cond():
            return True
        time.sleep(0.001)
    return cond()


def describe(hwnd):
    cls, title = ctypes.create_unicode_buffer(100), ctypes.create_unicode_buffer(100)
    user32.GetClassNameW(H(hwnd), cls, 100)
    user32.GetWindowTextW(H(hwnd), title, 100)
    return f"{cls.value}:{title.value[:30]}"


def key(vk, up=False):
    user32.keybd_event(vk, user32.MapVirtualKeyW(vk, 0), 2 if up else 0, 0)


dim_times = []


def hotkey(hwnd):
    """Presses Ctrl+Alt+S; returns milliseconds until the overlay is painted, or None."""
    veil = FindWindow("QuickSnapVeil", None)
    key(0x11)
    key(0x12)
    start = time.perf_counter()
    key(ord("S"))
    if veil and wait_for(lambda: IsVisible(veil) or IsVisible(hwnd)):
        dwmapi.DwmFlush()  # next composed frame: the dimming is now on the monitors
        dim_times.append((time.perf_counter() - start) * 1000)
    shown = wait_for(lambda: IsVisible(hwnd))
    if shown:
        SendTimeout(hwnd, 0, 0, 0, 2, 3000, None)  # returns once the hotkey handler has finished
    elapsed = (time.perf_counter() - start) * 1000
    key(ord("S"), True)
    key(0x12, True)
    key(0x11, True)
    return elapsed if shown else None


def escape(hwnd):
    key(0x1B)
    key(0x1B, True)
    return wait_for(lambda: not IsVisible(hwnd))


def mouse(hwnd, message, point, buttons=1):
    user32.SetCursorPos(point[0] + VX, point[1] + VY)  # keeps real mouse messages consistent
    Post(hwnd, message, buttons, ((point[1] & 0xFFFF) << 16) | (point[0] & 0xFFFF))
    time.sleep(0.08)


def down(h, p):
    mouse(h, 0x201, p)


def move(h, p):
    mouse(h, 0x200, p)


def up(h, p):
    mouse(h, 0x202, p, 0)


def drag_during_dimming(hwnd, a, b):
    """Real button press while only the veil is up, then release once the overlay is there."""
    veil = FindWindow("QuickSnapVeil", None)
    before = SequenceNumber()
    user32.SetCursorPos(a[0] + VX, a[1] + VY)
    time.sleep(0.2)
    key(0x11), key(0x12), key(ord("S"))
    wait_for(lambda: IsVisible(veil))
    time.sleep(0.045)  # past the first blit, still well before the overlay
    user32.mouse_event(2, 0, 0, 0, 0)
    early = not IsVisible(hwnd)
    wait_for(lambda: IsVisible(hwnd))
    SendTimeout(hwnd, 0, 0, 0, 2, 3000, None)
    key(ord("S"), True), key(0x12, True), key(0x11, True)
    time.sleep(0.1)
    user32.SetCursorPos(b[0] + VX, b[1] + VY)
    time.sleep(0.1)
    user32.mouse_event(4, 0, 0, 0, 0)
    closed = wait_for(lambda: not IsVisible(hwnd))
    wait_for(lambda: SequenceNumber() != before)
    time.sleep(0.15)
    img, _ = clipboard_image()
    want = expected_crop((a[0], a[1], b[0] + 1, b[1] + 1))
    same = img is not None and img.size == want.size and ImageChops.difference(img, want).getbbox() is None
    check("a drag started while the screen is still dimming is kept", early and closed and same,
          f"pressed before overlay={early} closed={closed} size={img and img.size} want={want.size}")
    if IsVisible(hwnd):
        escape(hwnd)


def open_clipboard():
    if not wait_for(lambda: OpenClipboard(None)):
        raise RuntimeError("clipboard busy")


def save_clipboard():
    saved, fmt = [], 0
    open_clipboard()
    try:
        while True:
            fmt = EnumFormats(fmt)
            if not fmt:
                return saved
            if fmt in (2, 3, 9, 14, 0x80, 0x82, 0x83, 0x8E):
                continue  # not plain memory blocks
            handle = GetData(fmt)
            size = GlobalSize(handle) if handle else 0
            if size:
                saved.append((fmt, ctypes.string_at(GlobalLock(handle), size)))
                GlobalUnlock(handle)
    finally:
        CloseClipboard()


def restore_clipboard(saved):
    open_clipboard()
    EmptyClipboard()
    for fmt, data in saved:
        handle = GlobalAlloc(2, len(data))
        ctypes.memmove(GlobalLock(handle), data, len(data))
        GlobalUnlock(handle)
        SetData(fmt, handle)
    CloseClipboard()


def clipboard_image():
    """Returns (RGB image, lowest alpha) from CF_DIB."""
    open_clipboard()
    try:
        handle = GetData(8)
        if not handle:
            return None, None
        data = ctypes.string_at(GlobalLock(handle), GlobalSize(handle))
        GlobalUnlock(handle)
    finally:
        CloseClipboard()
    size, width, height, _, bits, compression = struct.unpack_from("<IiiHHI", data)
    offset = size + (12 if compression == 3 and size == 40 else 0)
    img = Image.frombytes("RGBA", (width, abs(height)), data[offset:offset + width * abs(height) * 4],
                          "raw", "BGRA", 0, -1 if height > 0 else 1)
    return img.convert("RGB"), img.getchannel("A").getextrema()[0]


def expected_crop(sel):
    visible = Image.composite(PATTERN, Image.new("RGB", (VW, VH)), ON_SCREEN)
    return visible.crop(sel)


def drag_and_check_clipboard(hwnd, name, a, b):
    sel = (min(a[0], b[0]), min(a[1], b[1]), max(a[0], b[0]) + 1, max(a[1], b[1]) + 1)
    before = SequenceNumber()
    if hotkey(hwnd) is None:
        check(name, False, "overlay did not open")
        return
    down(hwnd, a)
    move(hwnd, b)
    up(hwnd, b)
    closed = wait_for(lambda: not IsVisible(hwnd))
    wait_for(lambda: SequenceNumber() != before)
    time.sleep(0.15)
    img, alpha = clipboard_image()
    want = expected_crop(sel)
    same = img is not None and img.size == want.size and ImageChops.difference(img, want).getbbox() is None
    detail = "no image" if img is None else f"size {img.size} want {want.size} alpha>={alpha}"
    if img is not None and img.size == want.size and not same:
        detail += f" differs in {ImageChops.difference(img, want).getbbox()}"
    check(name, closed and same and alpha == 255, detail)


class MemoryCounters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
        (n, ctypes.c_size_t) for n in ("peak_ws", "ws", "a", "b", "c", "d", "pagefile", "peak_pagefile", "private")]


def usage(proc):
    handle = H(int(proc._handle))
    mem = MemoryCounters(cb=ctypes.sizeof(MemoryCounters))
    psapi.GetProcessMemoryInfo(handle, ctypes.byref(mem), mem.cb)
    times = [wintypes.FILETIME() for _ in range(4)]
    kernel32.GetProcessTimes(handle, *[ctypes.byref(t) for t in times])
    cpu = sum((t.dwHighDateTime << 32 | t.dwLowDateTime) for t in times[2:]) / 1e4
    handles = wintypes.DWORD()
    kernel32.GetProcessHandleCount(handle, ctypes.byref(handles))
    return dict(ws=mem.ws / 2**20, private=mem.private / 2**20, cpu_ms=cpu,
                gdi=GuiResources(handle, 0), user=GuiResources(handle, 1), handles=handles.value)


def latency(hwnd, runs):
    times = []
    for _ in range(runs):
        t = hotkey(hwnd)
        if t is not None:
            times.append(t)
        escape(hwnd)
        time.sleep(0.15)
    return times


def summary(times):
    if not times:
        return "no successful runs"
    return f"median {statistics.median(times):.0f} ms, min {min(times):.0f}, max {max(times):.0f}, n={len(times)}"


def main(out):
    os.makedirs(out, exist_ok=True)
    if FindWindow("QuickSnap", None):
        sys.exit("QuickSnap is already running; quit it first (QuickSnap.exe --quit).")
    cursor = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(cursor))
    saved = save_clipboard()
    pattern = subprocess.Popen([sys.executable, "-E", "-P", os.path.join(ROOT, "tests", "pattern.py")],
                               stdout=subprocess.PIPE, text=True)
    app = None
    try:
        assert pattern.stdout.readline().strip() == "ready"
        app = subprocess.Popen([EXE, "--startup"])
        check("window created", wait_for(lambda: FindWindow("QuickSnap", None)))
        hwnd = FindWindow("QuickSnap", None)
        time.sleep(0.8)
        check("test pattern is what the screen shows", screen_diff(grab(), PATTERN, False) is None,
              str(screen_diff(grab(), PATTERN, False)))
        idle0 = usage(app)

        primary, work, _ = MONS[0]
        before_focus = Foreground()
        first_ms = hotkey(hwnd)
        check("Ctrl+Alt+S opens the overlay", first_ms is not None, f"first capture after start: {first_ms or 0:.0f} ms")
        shot = grab()
        check("all monitors dimmed, nothing else changed", screen_diff(shot, expected_overlay()) is None,
              str(screen_diff(shot, expected_overlay())))
        for n, (_, w, _) in enumerate(MONS):
            box = watermark_box(w)
            changed = ImageChops.difference(shot.crop(box), DIMMED.crop(box)).getbbox()
            check(f"watermark on monitor {n + 1}", changed is not None, str(changed))
        shot.crop(watermark_box(work)).resize((880, 200), Image.NEAREST).save(os.path.join(out, "watermark.png"))

        a = (primary[0] + 200, primary[1] + 150)
        down(hwnd, a)
        move(hwnd, (a[0] + 900, a[1] + 600))
        big = (a[0], a[1], a[0] + 901, a[1] + 601)
        d = screen_diff(grab(), expected_overlay(big))
        check("selection is highlighted with a border", d is None, str(d))
        grab().crop((primary[0], primary[1], primary[2], primary[3])).resize((960, 540)).save(
            os.path.join(out, "overlay.png"))
        move(hwnd, (a[0] + 300, a[1] + 200))
        small = (a[0], a[1], a[0] + 301, a[1] + 201)
        d = screen_diff(grab(), expected_overlay(small))
        check("shrinking the selection repaints cleanly", d is None, str(d))
        move(hwnd, (a[0] - 120, a[1] - 90))
        flipped = (a[0] - 120, a[1] - 90, a[0] + 1, a[1] + 1)
        d = screen_diff(grab(), expected_overlay(flipped))
        check("dragging up and left repaints cleanly", d is None, str(d))
        before = SequenceNumber()
        check("Esc closes during a drag", escape(hwnd))
        check("Esc leaves the clipboard alone", SequenceNumber() == before)
        time.sleep(0.2)
        check("focus returns to the previous window", Foreground() == before_focus,
              f"now {describe(Foreground())}, before {describe(before_focus)}")

        check("overlay reopens", hotkey(hwnd) is not None)
        mouse(hwnd, 0x205, a, 0)
        check("right click cancels", wait_for(lambda: not IsVisible(hwnd)))

        before = SequenceNumber()
        hotkey(hwnd)
        down(hwnd, a)
        up(hwnd, a)
        check("a stray click keeps the overlay open", IsVisible(hwnd) and SequenceNumber() == before)
        escape(hwnd)

        hotkey(hwnd)
        check("second Ctrl+Alt+S closes the overlay", True)
        key(0x11), key(0x12), key(ord("S")), key(ord("S"), True), key(0x12, True), key(0x11, True)
        check("  ...and it did close", wait_for(lambda: not IsVisible(hwnd)))

        drag_and_check_clipboard(hwnd, "crop on the primary monitor", (primary[0] + 100, primary[1] + 120),
                                 (primary[0] + 700, primary[1] + 520))
        drag_and_check_clipboard(hwnd, "crop over the watermark has no watermark", (work[2] - 400, work[3] - 200),
                                 (work[2] - 1, work[3] - 1))
        for n, (rc, _, _) in enumerate(MONS[1:], 2):
            drag_and_check_clipboard(hwnd, f"crop on monitor {n}", (rc[0] + 50, rc[1] + 60),
                                     (rc[2] - 51, rc[3] - 61))
            drag_and_check_clipboard(hwnd, f"crop spanning monitor {n} and primary",
                                     ((rc[0] + rc[2]) // 2, (rc[1] + rc[3]) // 2),
                                     ((primary[0] + primary[2]) // 2, (primary[1] + primary[3]) // 2 + 40))
        drag_and_check_clipboard(hwnd, "corner to corner of the primary includes the last pixel",
                                 (primary[0], primary[1]), (primary[2] - 1, primary[3] - 1))

        dim_times.clear()
        drag_during_dimming(hwnd, (primary[0] + 300, primary[1] + 200), (primary[0] + 800, primary[1] + 600))

        idle = latency(hwnd, 20)
        check("latency idle, frozen image ready", len(idle) == 20, summary(idle))
        check("latency idle, screens dim", len(dim_times) == 20, summary(dim_times))
        burners = [subprocess.Popen([sys.executable, "-I", "-c", "while True: pass"],
                                    creationflags=subprocess.CREATE_NO_WINDOW) for _ in range(os.cpu_count())]
        try:
            time.sleep(3)
            dim_times.clear()
            busy = latency(hwnd, 20)
        finally:
            for b in burners:
                b.kill()
        check(f"latency with {len(burners)} busy processes, frozen image ready", len(busy) == 20, summary(busy))
        check(f"latency with {len(burners)} busy processes, screens dim", len(dim_times) == 20, summary(dim_times))

        time.sleep(1)
        first = usage(app)
        latency(hwnd, 15)
        time.sleep(1)
        second = usage(app)
        check("no GDI/USER/handle growth over 15 captures",
              second["gdi"] <= first["gdi"] and second["user"] <= first["user"]
              and second["handles"] <= first["handles"] + 2, f"{first} -> {second}")
        time.sleep(8)
        third = usage(app)
        check("uses no CPU while idle", third["cpu_ms"] - second["cpu_ms"] < 20,
              f"{third['cpu_ms'] - second['cpu_ms']:.0f} ms of CPU in 8 s")
        print(f"memory at start: private {idle0['private']:.1f} MB, working set {idle0['ws']:.1f} MB")
        print(f"memory after use: private {third['private']:.1f} MB, working set {third['ws']:.1f} MB")

        subprocess.run(f'"{EXE}" --quit ', timeout=10)  # trailing space, as PowerShell sends it
        check("--quit stops the running copy", wait_for(lambda: app.poll() is not None))
    finally:
        if app and app.poll() is None:
            app.kill()
        pattern.kill()
        restore_clipboard(saved)
        user32.SetCursorPos(cursor.x, cursor.y)
    print(f"{sum(results)}/{len(results)} passed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
