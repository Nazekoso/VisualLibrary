"""Drives one of the applications for visual checks: starts it with its own data folder, sends mouse and key
messages to its window only, and saves screenshots. Usage:
  python ui_drive.py <exe> <data-dir> [--arg file]... -- <step>...
Steps: size:W,H  move:X,Y  click:X,Y  rclick:X,Y  dbl:X,Y  drag:X,Y,X2,Y2  wheel:X,Y,N  down:X,Y  up:X,Y  key:NAME  text:...  wait:S  shot:FILE  pick:PATH  keep
Coordinates are DIPs inside the window. The pointer is moved only if the person has not used the computer for a minute."""
import ctypes, ctypes.wintypes as w, struct, subprocess, sys, time, zlib, os
u, g, k = ctypes.windll.user32, ctypes.windll.gdi32, ctypes.windll.kernel32
u.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
for f in ("SendMessageTimeoutW", "PostMessageW"): getattr(u, f).argtypes = None
VK = dict(LEFT=0x25, UP=0x26, RIGHT=0x27, DOWN=0x28, ENTER=13, ESC=27, SPACE=32, TAB=9, DEL=46, HOME=36, END=35, F11=0x7A, PLUS=0xBB, MINUS=0xBD, BACK=8)
def post(h, m, a, b): u.PostMessageW(w.HWND(h), w.UINT(m), w.WPARAM(a), w.LPARAM(b))
def find(pid, t=15):
    end = time.time() + t
    while time.time() < end:
        r = []
        def cb(h, _):
            p = w.DWORD(); u.GetWindowThreadProcessId(w.HWND(h), ctypes.byref(p))
            c = ctypes.create_unicode_buffer(99); u.GetClassNameW(w.HWND(h), c, 99)
            if p.value == pid and u.IsWindowVisible(w.HWND(h)) and "Wnd" in c.value: r.append(h)
            return True
        u.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)(cb), 0)
        if r: return r[0]
        time.sleep(.1)
    sys.exit("window not found; exit code %s" % proc.poll())
def pick(pid, path):   # answers the application's own open dialog
    P = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p); got = []; edits = []
    def cls(h): c = ctypes.create_unicode_buffer(99); u.GetClassNameW(w.HWND(h), c, 99); return c.value
    def top(h, _):
        q = w.DWORD(); u.GetWindowThreadProcessId(w.HWND(h), ctypes.byref(q))
        if q.value == pid and cls(h) == "#32770" and u.IsWindowVisible(w.HWND(h)): got.append(h)
        return True
    for _ in range(50):
        u.EnumWindows(P(top), 0)
        if got: break
        time.sleep(.1)
    if not got: return print("no dialog")
    time.sleep(1); shot(got[0], os.path.join(data, "dialog.png"))
    def kid(h, _):
        if cls(h) == "Edit" and u.IsWindowVisible(w.HWND(h)): edits.append(h)
        return True
    u.EnumChildWindows(w.HWND(got[0]), P(kid), 0)
    u.SendMessageTimeoutW(w.HWND(edits[-1]), 0x0C, None, ctypes.c_wchar_p(path), 2, 3000, None)
    post(got[0], 0x111, 1, 0); time.sleep(1)
    if u.IsWindow(w.HWND(got[0])): post(got[0], 0x111, 1, 0); time.sleep(1)   # a folder is entered first, then chosen
    print("dialog open" if u.IsWindow(w.HWND(got[0])) else "picked")
def shot(h, path):
    r = w.RECT(); u.GetClientRect(w.HWND(h), ctypes.byref(r)); p = w.POINT(0, 0); u.ClientToScreen(w.HWND(h), ctypes.byref(p))
    W, H = r.right, r.bottom
    g.CreateCompatibleDC.restype = g.CreateCompatibleBitmap.restype = u.GetDC.restype = ctypes.c_void_p
    s = u.GetDC(None); d = g.CreateCompatibleDC(ctypes.c_void_p(s)); b = g.CreateCompatibleBitmap(ctypes.c_void_p(s), W, H)
    g.SelectObject(ctypes.c_void_p(d), ctypes.c_void_p(b))
    g.BitBlt(ctypes.c_void_p(d), 0, 0, W, H, ctypes.c_void_p(s), p.x, p.y, 0x40CC0020)
    bi = struct.pack("<IiiHHIIiiII", 40, W, -H, 1, 32, 0, 0, 0, 0, 0, 0); buf = ctypes.create_string_buffer(W * H * 4)
    g.GetDIBits(ctypes.c_void_p(d), ctypes.c_void_p(b), 0, H, buf, bi, 0)
    a = bytearray(buf.raw); rgb = bytearray(W * H * 3); rgb[0::3] = a[2::4]; rgb[1::3] = a[1::4]; rgb[2::3] = a[0::4]
    raw = b"".join(b"\0" + bytes(rgb[y * W * 3:(y + 1) * W * 3]) for y in range(H))
    ch = lambda t, x: struct.pack(">I", len(x)) + t + x + struct.pack(">I", zlib.crc32(t + x))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(raw, 3)) + ch(b"IEND", b""))
i = sys.argv.index("--"); exe, data, args, steps = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:i], sys.argv[i + 1:]
os.makedirs(data, exist_ok=True)
proc = subprocess.Popen([exe, "--data-dir=" + data] + args)
h = find(proc.pid); time.sleep(.7)
class LI(ctypes.Structure): _fields_ = [("n", w.UINT), ("t", w.DWORD)]
li = LI(8, 0); u.GetLastInputInfo(ctypes.byref(li)); idle = k.GetTickCount() - li.t > 60000
old = w.POINT(); u.GetCursorPos(ctypes.byref(old))
def px(v): return int(round(v * u.GetDpiForWindow(w.HWND(h)) / 96))
def at(x, y): return (px(y) << 16) | (px(x) & 0xFFFF)
def move(x, y):
    if idle:
        p = w.POINT(px(x), px(y)); u.ClientToScreen(w.HWND(h), ctypes.byref(p)); u.SetCursorPos(p.x, p.y)
    else: post(h, 0x200, 0, at(x, y))
    time.sleep(.05)
keep = False
u.SetWindowPos(w.HWND(h), w.HWND(-1), 0, 0, 0, 0, 0x13)   # topmost only while testing, so nothing covers the screenshot
try:
    for s in steps:
        if proc.poll() is not None: sys.exit("application ended with code %s before %s" % (proc.returncode, s))
        c, _, v = s.partition(":"); n = [float(q) for q in v.split(",")] if c in ("size", "move", "click", "rclick", "dbl", "drag", "wheel", "down", "up") else None
        if c == "size": u.SetWindowPos(w.HWND(h), None, 60, 40, px(n[0]), px(n[1]), 0x14); time.sleep(.3)
        elif c == "move": move(*n)
        elif c in ("click", "dbl"):
            move(*n); post(h, 0x201, 1, at(*n)); time.sleep(.04); post(h, 0x202, 0, at(*n))
            if c == "dbl": time.sleep(.03); post(h, 0x203, 1, at(*n)); time.sleep(.04); post(h, 0x202, 0, at(*n))
            time.sleep(.12)
        elif c in ("down", "up"): move(*n); post(h, 0x201 if c == "down" else 0x202, int(c == "down"), at(*n)); time.sleep(.12)
        elif c == "rclick": move(*n); post(h, 0x205, 0, at(*n)); time.sleep(.3)
        elif c == "drag":
            move(n[0], n[1]); post(h, 0x201, 1, at(n[0], n[1])); time.sleep(.05)
            for q in range(1, 9):
                x, y = n[0] + (n[2] - n[0]) * q / 8, n[1] + (n[3] - n[1]) * q / 8
                if idle: move(x, y)
                else: post(h, 0x200, 1, at(x, y)); time.sleep(.03)
            post(h, 0x202, 0, at(n[2], n[3])); time.sleep(.1)
        elif c == "wheel":
            p = w.POINT(px(n[0]), px(n[1])); u.ClientToScreen(w.HWND(h), ctypes.byref(p)); move(n[0], n[1])
            post(h, 0x20A, (int(n[2] * 120) & 0xFFFF) << 16, (p.y << 16) | (p.x & 0xFFFF)); time.sleep(.1)
        elif c == "key": post(h, 0x100, VK.get(v, ord(v[0]) if v else 0), 0); time.sleep(.12)
        elif c == "text":
            for q in v: post(h, 0x102, ord(q), 0)
            time.sleep(.2)
        elif c == "wait": time.sleep(float(v))
        elif c == "shot": shot(h, v)
        elif c == "pick": pick(proc.pid, v)
        elif c == "keep": keep = True
finally:
    if idle: u.SetCursorPos(old.x, old.y)
    if not keep:
        post(h, 0x10, 0, 0)
        try: print("closed, code", proc.wait(8))
        except subprocess.TimeoutExpired: proc.kill(); print("did not close: killed")
    else: print("pid", proc.pid)
