"""Diagnose whether synthetic input reaches the Hyper-V vmconnect window."""
import ctypes
import ctypes.wintypes as wt
import time

user32 = ctypes.WinDLL('user32', use_last_error=True)

try:
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
except Exception:
    pass


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [('dx', wt.LONG), ('dy', wt.LONG), ('mouseData', wt.DWORD),
                ('dwFlags', wt.DWORD), ('time', wt.DWORD),
                ('dwExtraInfo', ctypes.POINTER(wt.ULONG))]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [('wVk', wt.WORD), ('wScan', wt.WORD), ('dwFlags', wt.DWORD),
                ('time', wt.DWORD), ('dwExtraInfo', ctypes.POINTER(wt.ULONG))]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [('uMsg', wt.DWORD), ('wParamL', wt.WORD), ('wParamH', wt.WORD)]


class _U(ctypes.Union):
    _fields_ = [('mi', MOUSEINPUT), ('ki', KEYBDINPUT), ('hi', HARDWAREINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ('u',)
    _fields_ = [('type', wt.DWORD), ('u', _U)]


def send(inputs):
    arr = (INPUT * len(inputs))(*inputs)
    n = user32.SendInput(len(inputs), arr, ctypes.sizeof(INPUT))
    err = ctypes.get_last_error()
    return n, err


def find(title):
    hits = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, wt.HWND, wt.LPARAM)
    def cb(h, _):
        n = user32.GetWindowTextLengthW(h)
        if n:
            b = ctypes.create_unicode_buffer(n + 1)
            user32.GetWindowTextW(h, b, n + 1)
            if title.lower() in b.value.lower():
                hits.append((h, b.value))
        return True

    user32.EnumWindows(cb, 0)
    return hits


hwnd, title = find('Win7-32')[0]
print('target:', title, hwnd)

fg = user32.GetForegroundWindow()
print('foreground before:', fg, end=' ')
buf = ctypes.create_unicode_buffer(300)
user32.GetWindowTextW(fg, buf, 300)
print('(%s)' % buf.value)

r = user32.SetForegroundWindow(hwnd)
print('SetForegroundWindow ->', r, 'err', ctypes.get_last_error())
time.sleep(0.5)

fg = user32.GetForegroundWindow()
buf = ctypes.create_unicode_buffer(300)
user32.GetWindowTextW(fg, buf, 300)
print('foreground after :', fg, '(%s)' % buf.value)
print('target window class:', end=' ')
cls = ctypes.create_unicode_buffer(300)
user32.GetClassNameW(hwnd, cls, 300)
print(cls.value)

# try a keyboard event and see if it lands
before = user32.GetForegroundWindow()
ki = KEYBDINPUT()
ki.wVk = 0x5B
inp = INPUT(type=1)
inp.ki = ki
n, err = send([inp])
print('SendInput WIN key ->', n, 'err', err)

# check cursor position moved
pt = wt.POINT()
user32.GetCursorPos(ctypes.byref(pt))
print('cursor now at', pt.x, pt.y)

print('screen metrics:', user32.GetSystemMetrics(0), user32.GetSystemMetrics(1))
print('virtual:', user32.GetSystemMetrics(76), user32.GetSystemMetrics(77),
      user32.GetSystemMetrics(78), user32.GetSystemMetrics(79))
