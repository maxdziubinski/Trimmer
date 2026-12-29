"""Drives the real Trimmer window through messages, without taking the user's focus."""
import ctypes as C, ctypes.wintypes as W, os, subprocess, time
from PIL import Image
u, g = C.windll.user32, C.windll.gdi32
u.SetProcessDpiAwarenessContext(C.c_void_p(-4))
for f, r, a in ((u.SendMessageW, C.c_ssize_t, (W.HWND, W.UINT, C.c_size_t, C.c_ssize_t)), (u.PostMessageW, W.BOOL, (W.HWND, W.UINT, C.c_size_t, C.c_ssize_t)),
                (u.GetDlgItem, W.HWND, (W.HWND, C.c_int)), (u.GetDC, W.HDC, (W.HWND,)), (u.PrintWindow, W.BOOL, (W.HWND, W.HDC, W.UINT))): f.restype, f.argtypes = r, a
for f in (g.CreateCompatibleDC, g.CreateCompatibleBitmap, g.SelectObject): f.restype = C.c_void_p
u.ReleaseDC.argtypes = (W.HWND, W.HDC); g.CreateCompatibleBitmap.argtypes = (W.HDC, C.c_int, C.c_int); g.SelectObject.argtypes = (C.c_void_p, C.c_void_p); g.CreateCompatibleDC.argtypes = (W.HDC,)
g.GetDIBits.argtypes = (C.c_void_p, C.c_void_p, W.UINT, W.UINT, C.c_void_p, C.c_void_p, W.UINT); g.DeleteObject.argtypes = g.DeleteDC.argtypes = (C.c_void_p,)
ID = {n: 100 + i for i, n in enumerate("open menu play playsel loop prevf nextf zout zin zsel zfit mute vol start setstart end setend wave fast precise format path browse export openout showout".split())}
VK = dict(space=0x20, left=0x25, right=0x27, home=0x24, end=0x23, esc=0x1B, enter=0x0D, comma=0xBC, period=0xBE, tab=9, up=0x26, down=0x28)

class App:
    def __init__(self, exe, *args, show=4, env=None):
        si = subprocess.STARTUPINFO(); si.dwFlags = 1; si.wShowWindow = show
        self.t0 = time.perf_counter(); self.p = subprocess.Popen([os.path.abspath(exe), *map(os.path.abspath, args)], startupinfo=si, env={**os.environ, **(env or {})}); self.h = None
        while not self.h and time.perf_counter() - self.t0 < 10:
            self.h = self._find(); self.h or time.sleep(0.002)
        t = u.GetWindowThreadProcessId(self.h, None); me = C.windll.kernel32.GetCurrentThreadId()
        time.sleep(0.05); u.AttachThreadInput(me, t, True); u.SetFocus(self.h); u.AttachThreadInput(me, t, False)   # thread focus only, not the foreground
    def focus(self, n):
        t = u.GetWindowThreadProcessId(self.h, None); me = C.windll.kernel32.GetCurrentThreadId()
        u.AttachThreadInput(me, t, True); u.SetFocus(self.ctl(n) if n else self.h); u.AttachThreadInput(me, t, False); time.sleep(0.05)
    def open(self, path):
        class CD(C.Structure): _fields_ = [("d", C.c_size_t), ("n", W.DWORD), ("p", C.c_void_p)]
        b = C.create_unicode_buffer(os.path.abspath(path)); cd = CD(0x5452494D, len(b.value.encode("utf-16-le")), C.cast(b, C.c_void_p).value); u.SendMessageW(self.h, 0x4A, 0, C.addressof(cd))
    def dialog(self, wait=2.0):
        """A message box owned by the app, if one is open."""
        t0 = time.time()
        while time.time() - t0 < wait:
            out = []
            @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
            def cb(h, _):
                p = W.DWORD(); u.GetWindowThreadProcessId(h, C.byref(p)); b = C.create_unicode_buffer(64); u.GetClassNameW(h, b, 64)
                if p.value == self.p.pid and b.value == "#32770" and u.IsWindowVisible(h): out.append(h)
                return True
            u.EnumWindows(cb, 0)
            if out: return out[0]
            time.sleep(0.03)
    def answer(self, dlg, button): u.PostMessageW(dlg, 0x111, button, 0); time.sleep(0.2)
    def _find(self):
        out = []
        @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def cb(h, _):
            p = W.DWORD(); u.GetWindowThreadProcessId(h, C.byref(p)); b = C.create_unicode_buffer(64); u.GetClassNameW(h, b, 64)
            if p.value == self.p.pid and b.value == "TrimmerWindow" and u.IsWindowVisible(h): out.append(h)
            return True
        u.EnumWindows(cb, 0); return out[0] if out else None
    def ctl(self, n): return u.GetDlgItem(self.h, ID[n])
    def click(self, n, wait=0.15): u.PostMessageW(self.ctl(n), 0xF5, 0, 0); time.sleep(wait)
    def text(self, n):
        h = self.ctl(n) if n else self.h; k = u.SendMessageW(h, 14, 0, 0); b = C.create_unicode_buffer(k + 1); u.SendMessageW(h, 13, k + 1, C.cast(b, C.c_void_p).value); return b.value
    def set(self, n, s, enter=True):
        b = C.create_unicode_buffer(s); u.SendMessageW(self.ctl(n), 12, 0, C.cast(b, C.c_void_p).value)
        if enter: u.SendMessageW(self.ctl(n), 0x100, 13, 0)
        time.sleep(0.05)
    def key(self, k, ctrl=False, shift=False, wait=0.08, to=None):
        v = VK.get(k) or ord(k.upper()); me = C.windll.kernel32.GetCurrentThreadId(); t = u.GetWindowThreadProcessId(self.h, None)
        if ctrl or shift:
            u.AttachThreadInput(me, t, True); s = (C.c_ubyte * 256)()
            if ctrl: s[0x11] = 0x80
            if shift: s[0x10] = 0x80
            u.SetKeyboardState(s)
        u.PostMessageW(to or self.h, 0x100, v, 1); time.sleep(wait)
        if ctrl or shift: u.SetKeyboardState((C.c_ubyte * 256)()); u.AttachThreadInput(me, t, False)
    def mouse(self, msg, x, y, w=0): u.PostMessageW(self.h, msg, w, (y << 16) | (x & 0xffff)); time.sleep(0.02)
    def drag(self, x0, y0, x1, y1, steps=8, up=True):
        self.mouse(0x201, x0, y0, 1)
        for i in range(1, steps + 1): self.mouse(0x200, x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps, 1)
        if up: self.mouse(0x202, x1, y1)
    def size(self, w, h): u.SetWindowPos(self.h, None, 0, 0, w, h, 0x16); time.sleep(0.2)
    def client(self): r = W.RECT(); u.GetClientRect(self.h, C.byref(r)); return r.right, r.bottom
    def rect(self, n):
        r = W.RECT(); u.GetWindowRect(self.ctl(n), C.byref(r)); u.MapWindowPoints(None, self.h, C.byref(r), 2); return r.left, r.top, r.right, r.bottom
    def shot(self, path):
        r = W.RECT(); u.GetWindowRect(self.h, C.byref(r)); w, h = r.right - r.left, r.bottom - r.top
        dc = u.GetDC(None); m = g.CreateCompatibleDC(dc); b = g.CreateCompatibleBitmap(dc, w, h); g.SelectObject(m, b); u.PrintWindow(self.h, m, 2)
        class BI(C.Structure): _fields_ = [("s", W.DWORD), ("w", W.LONG), ("h", W.LONG), ("p", W.WORD), ("b", W.WORD), ("c", W.DWORD), ("r", C.c_byte * 20)]
        i = BI(40, w, -h, 1, 32, 0); buf = C.create_string_buffer(w * h * 4); g.GetDIBits(m, b, 0, h, buf, C.byref(i), 0)
        Image.frombuffer("RGB", (w, h), buf, "raw", "BGRX", 0, 1).save(path); g.DeleteObject(b); g.DeleteDC(m); u.ReleaseDC(None, dc)
    def popup(self):
        out = []
        @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def cb(h, _):
            p = W.DWORD(); u.GetWindowThreadProcessId(h, C.byref(p)); b = C.create_unicode_buffer(64); u.GetClassNameW(h, b, 64)
            if p.value == self.p.pid and b.value == "#32768" and u.IsWindowVisible(h): out.append(h)
            return True
        u.EnumWindows(cb, 0); return out[0] if out else None   # topmost first, so a submenu comes before its parent
    def pick(self, button, *labels):
        """Opens a button's menu and picks an item by label, going through submenus. Returns the labels seen."""
        self.click(button, 0); seen, last = [], None
        for i, label in enumerate(labels):
            t0 = time.time()
            while (not (m := self.popup()) or m == last) and time.time() - t0 < 5: time.sleep(.03)
            if not m or m == last: return seen
            time.sleep(.1); last = m
            hm = u.SendMessageW(m, 0x1E1, 0, 0); items = []
            for n in range(u.GetMenuItemCount(C.c_void_p(hm))): b = C.create_unicode_buffer(99); u.GetMenuStringW(C.c_void_p(hm), n, b, 99, 0x400); items.append(b.value)
            seen += items; n = next((k for k, t in enumerate(items) if t.startswith(label)), None)
            if n is None: self.key("esc"); return seen
            for msg in (0x1E5, 0x1ED, 0x1EF): u.PostMessageW(m, msg, n, 0)   # select, button down, button up
        t0 = time.time()
        while self.popup() and time.time() - t0 < 5: time.sleep(.03)
        time.sleep(.15); return seen
    def close(self):
        u.PostMessageW(self.h, 16, 0, 0)
        try: return self.p.wait(8)
        except subprocess.TimeoutExpired: self.p.kill(); return "hung"
