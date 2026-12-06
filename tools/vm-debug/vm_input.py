"""Drive the Hyper-V vmconnect console with synthetic mouse input.

The console forwards clicks into the guest, so the same screen coordinates
that appear in a PrintWindow capture map straight onto the guest screen.

Usage:
  python vm_input.py info            -> window rect, dpi, scale mapping
  python vm_input.py click X Y       -> click at capture-pixel coords
  python vm_input.py dclick X Y
  python vm_input.py type "text"
  python vm_input.py key ENTER
  python vm_input.py shot out.png    -> recapture console
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time

user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32', use_last_error=True)


def _enable_dpi_awareness():
    """Report every coordinate in physical pixels so clicks land exactly."""
    try:
        ctypes.WinDLL('user32').SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
        return
    except (AttributeError, OSError):
        pass
    try:
        ctypes.WinDLL('shcore').SetProcessDpiAwareness(2)
        return
    except (AttributeError, OSError):
        pass
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass


_enable_dpi_awareness()

MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
MOUSEEVENTF_WHEEL = 0x0800
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_UNICODE = 0x0004
KEYEVENTF_SCANCODE = 0x0008
MAPVK_VK_TO_VSC = 0

SRCCOPY = 0x00CC0020
PW_RENDERFULLCONTENT = 0x00000002


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [('biSize', wt.DWORD), ('biWidth', ctypes.c_long),
                ('biHeight', ctypes.c_long), ('biPlanes', wt.WORD),
                ('biBitCount', wt.WORD), ('biCompression', wt.DWORD),
                ('biSizeImage', wt.DWORD), ('biXPelsPerMeter', ctypes.c_long),
                ('biYPelsPerMeter', ctypes.c_long), ('biClrUsed', wt.DWORD),
                ('biClrImportant', wt.DWORD)]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [('bmiHeader', BITMAPINFOHEADER), ('bmiColors', wt.DWORD * 3)]


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [('dx', wt.LONG), ('dy', wt.LONG), ('mouseData', wt.DWORD),
                ('dwFlags', wt.DWORD), ('time', wt.DWORD),
                ('dwExtraInfo', ctypes.POINTER(wt.ULONG))]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [('wVk', wt.WORD), ('wScan', wt.WORD), ('dwFlags', wt.DWORD),
                ('time', wt.DWORD), ('dwExtraInfo', ctypes.POINTER(wt.ULONG))]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [('uMsg', wt.DWORD), ('wParamL', wt.WORD), ('wParamH', wt.WORD)]


class _INPUTUNION(ctypes.Union):
    _fields_ = [('mi', MOUSEINPUT), ('ki', KEYBDINPUT), ('hi', HARDWAREINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ('u',)
    _fields_ = [('type', wt.DWORD), ('u', _INPUTUNION)]


def find_console():
    hits = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)
    def cb(hwnd, _):
        if not user32.IsWindowVisible(hwnd):
            return True
        n = user32.GetWindowTextLengthW(hwnd)
        if n == 0:
            return True
        buf = ctypes.create_unicode_buffer(n + 1)
        user32.GetWindowTextW(hwnd, buf, n + 1)
        if 'Win7-32' in buf.value and 'vmconnect' in buf.value.lower():
            hits.append(hwnd)
        if 'Win7-32' in buf.value and len(hits) == 0:
            hits.append(hwnd)
        return True

    user32.EnumWindows(cb, 0)
    return hits[0] if hits else None


def window_geom(hwnd):
    rect = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    w = rect.right - rect.left
    h = rect.bottom - rect.top
    return rect, w, h


def capture_size(hwnd):
    rect, w, h = window_geom(hwnd)
    return w, h


def send_input(inputs):
    arr = (INPUT * len(inputs))(*inputs)
    user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT))


def move_abs(x, y):
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)
    mi = MOUSEINPUT()
    mi.dx = int(x * 65535 / (sw - 1))
    mi.dy = int(y * 65535 / (sh - 1))
    mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE
    inp = INPUT(type=0)
    inp.mi = mi
    send_input([inp])


def click_at(x, y, double=False, button='left'):
    move_abs(x, y)
    time.sleep(0.15)
    if button == 'right':
        down_flag, up_flag = MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP
    else:
        down_flag, up_flag = MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP
    for _ in range(2 if double else 1):
        mi = MOUSEINPUT()
        mi.dwFlags = down_flag
        inp = INPUT(type=0)
        inp.mi = mi
        send_input([inp])
        time.sleep(0.05)
        mi = MOUSEINPUT()
        mi.dwFlags = up_flag
        inp = INPUT(type=0)
        inp.mi = mi
        send_input([inp])
        time.sleep(0.05)
        if double:
            time.sleep(0.08)


def type_text(text):
    """Type ASCII text using hardware scancodes.

    The Hyper-V console forwards scancodes faithfully but drops
    KEYEVENTF_UNICODE events, so every character is sent as scancode +
    shift state instead.
    """
    for ch in text:
        vk = user32.VkKeyScanW(ord(ch))
        if vk == -1:
            continue
        vkey = vk & 0xFF
        shift = (vk >> 8) & 1
        scan = user32.MapVirtualKeyW(vkey, 0)     # 0 = MAPVK_VK_TO_VSC
        if shift:
            vk_down(VK['SHIFT'])
            time.sleep(0.01)
        ki = KEYBDINPUT()
        ki.wVk = vkey
        ki.wScan = scan
        ki.dwFlags = KEYEVENTF_SCANCODE
        inp = INPUT(type=1)
        inp.ki = ki
        send_input([inp])
        time.sleep(0.02)
        ki2 = KEYBDINPUT()
        ki2.wVk = vkey
        ki2.wScan = scan
        ki2.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP
        inp2 = INPUT(type=1)
        inp2.ki = ki2
        send_input([inp2])
        if shift:
            vk_up(VK['SHIFT'])
        time.sleep(0.02)


def vk_down(vk):
    ki = KEYBDINPUT()
    ki.wVk = vk
    ki.dwFlags = 0
    inp = INPUT(type=1)
    inp.ki = ki
    send_input([inp])


def vk_up(vk):
    ki = KEYBDINPUT()
    ki.wVk = vk
    ki.dwFlags = KEYEVENTF_KEYUP
    inp = INPUT(type=1)
    inp.ki = ki
    send_input([inp])


def press_vk(vk):
    vk_down(vk)
    time.sleep(0.03)
    vk_up(vk)
    time.sleep(0.03)


VK = {'ENTER': 0x0D, 'ESC': 0x1B, 'TAB': 0x09, 'BACK': 0x08,
      'CTRL': 0x11, 'SHIFT': 0x10, 'ALT': 0x12, 'DEL': 0x2E,
      'F2': 0x71, 'SPACE': 0x20, 'LEFT': 0x25, 'UP': 0x26,
      'RIGHT': 0x27, 'DOWN': 0x28,
      'WIN': 0x5B, 'LWIN': 0x5B, 'RWIN': 0x5C, 'APPS': 0x5D,
      'HOME': 0x24, 'END': 0x23, 'PGUP': 0x21, 'PGDN': 0x22,
      'F4': 0x73, 'F5': 0x74, 'F10': 0x79,
      'A': 0x41, 'B': 0x42, 'C': 0x43, 'D': 0x44, 'E': 0x45,
      'F': 0x46, 'G': 0x47, 'H': 0x48, 'I': 0x49, 'J': 0x4A,
      'K': 0x4B, 'L': 0x4C, 'M': 0x4D, 'N': 0x4E, 'O': 0x4F,
      'P': 0x50, 'Q': 0x51, 'R': 0x52, 'S': 0x53, 'T': 0x54,
      'U': 0x55, 'V': 0x56, 'W': 0x57, 'X': 0x58, 'Y': 0x59,
      'Z': 0x5A}


def press_key(name):
    if name.upper() in VK:
        press_vk(VK[name.upper()])
    elif len(name) == 1:
        type_text(name)
    else:
        raise SystemExit('unknown key ' + name)


def hotkey(mod, key):
    """Press modifier, press key, release key, release modifier."""
    mv, kv = VK[mod.upper()], VK[key.upper()]
    vk_down(mv)
    time.sleep(0.04)
    vk_down(kv)
    time.sleep(0.04)
    vk_up(kv)
    time.sleep(0.04)
    vk_up(mv)
    time.sleep(0.06)


def grab(hwnd, out):
    rect, w, h = window_geom(hwnd)
    hdc_src = user32.GetWindowDC(hwnd)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_src)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_src, w, h)
    gdi32.SelectObject(hdc_mem, hbmp)
    user32.PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT)
    bi = BITMAPINFO()
    bi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bi.bmiHeader.biWidth = w
    bi.bmiHeader.biHeight = -h
    bi.bmiHeader.biPlanes = 1
    bi.bmiHeader.biBitCount = 32
    bi.bmiHeader.biCompression = 0
    buf = ctypes.create_string_buffer(w * h * 4)
    gdi32.GetDIBits(hdc_mem, hbmp, 0, h, buf, ctypes.byref(bi), 0)
    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc_mem)
    user32.ReleaseDC(hwnd, hdc_src)
    from PIL import Image
    img = Image.frombuffer('RGBA', (w, h), buf.raw, 'raw', 'BGRA', 0, 1)
    img.convert('RGB').save(out)
    return w, h


def focus(hwnd):
    user32.ShowWindow(hwnd, 9)          # SW_RESTORE
    user32.SetForegroundWindow(hwnd)
    time.sleep(0.4)


def main():
    cmd = sys.argv[1]
    hwnd = find_console()
    if hwnd is None:
        raise SystemExit('vmconnect window for Win7-32 not found')
    rect, w, h = window_geom(hwnd)
    sw = user32.GetSystemMetrics(0)
    sh = user32.GetSystemMetrics(1)

    if cmd == 'info':
        print('hwnd=%s' % hwnd)
        print('window rect L=%d T=%d R=%d B=%d  (%dx%d)' % (rect.left, rect.top, rect.right, rect.bottom, w, h))
        print('screen %dx%d' % (sw, sh))
        try:
            dpi = user32.GetDpiForWindow(hwnd)
        except AttributeError:
            dpi = 96
        print('dpi=%d scale=%.3f' % (dpi, dpi / 96.0))
    elif cmd == 'move':
        focus(hwnd)
        x = int(sys.argv[2]) + rect.left
        y = int(sys.argv[3]) + rect.top
        move_abs(x, y)
        time.sleep(0.2)
        pt = wt.POINT()
        user32.GetCursorPos(ctypes.byref(pt))
        print('requested capture(%s,%s) -> screen(%d,%d) ; cursor now (%d,%d)' %
              (sys.argv[2], sys.argv[3], x, y, pt.x, pt.y))
    elif cmd == 'click':
        focus(hwnd)
        x = int(sys.argv[2]) + rect.left
        y = int(sys.argv[3]) + rect.top
        click_at(x, y, double=False)
    elif cmd == 'rclick':
        focus(hwnd)
        x = int(sys.argv[2]) + rect.left
        y = int(sys.argv[3]) + rect.top
        click_at(x, y, double=False, button='right')
    elif cmd == 'dclick':
        focus(hwnd)
        x = int(sys.argv[2]) + rect.left
        y = int(sys.argv[3]) + rect.top
        click_at(x, y, double=True)
    elif cmd == 'type':
        focus(hwnd)
        type_text(sys.argv[2])
    elif cmd == 'key':
        focus(hwnd)
        press_key(sys.argv[2])
    elif cmd == 'hotkey':
        focus(hwnd)
        hotkey(sys.argv[2], sys.argv[3])
    elif cmd == 'shot':
        w2, h2 = grab(hwnd, sys.argv[2])
        print('saved %s (%dx%d)' % (sys.argv[2], w2, h2))
    else:
        raise SystemExit('unknown command ' + cmd)


if __name__ == '__main__':
    main()
