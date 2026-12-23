#!/usr/bin/env python3
"""Drive an X server with synthetic input (XTest). For tests only.

  xdrive.py move X Y | click X Y [button] | dclick X Y | drag X1 Y1 X2 Y2 [button]
            in TITLE (later coordinates are inside that window) | in root
            key Ctrl+Alt+t | keydown K | keyup K | type TEXT | sleep S
Commands can be chained with ','.  Refuses to touch display :0.
"""
import ctypes, os, sys, time

if os.environ.get("DISPLAY", "").split(".")[0] in ("", ":0", ":1"):
    sys.exit("xdrive: refusing to drive a real display")
X = ctypes.CDLL("libX11.so.6"); T = ctypes.CDLL("libXtst.so.6")
X.XOpenDisplay.restype = ctypes.c_void_p
X.XStringToKeysym.restype = ctypes.c_ulong
X.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X.XkbKeycodeToKeysym.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_int]
X.XkbKeycodeToKeysym.restype = ctypes.c_ulong
X.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
for f in ("XTestFakeMotionEvent", "XTestFakeButtonEvent", "XTestFakeKeyEvent"):
    getattr(T, f).argtypes = [ctypes.c_void_p] + [ctypes.c_int] * (3 if "Motion" in f else 2) + [ctypes.c_ulong]
d = X.XOpenDisplay(None)
if not d: sys.exit("xdrive: no display")
MOD = {"ctrl": "Control_L", "alt": "Alt_L", "shift": "Shift_L", "super": "Super_L"}
CH = {" ": "space", "\n": "Return", "/": "slash", ".": "period", ",": "comma", "-": "minus", "=": "equal", ":": "colon",
      "+": "plus", "*": "asterisk", "_": "underscore", "'": "apostrophe", "!": "exclam", "(": "parenleft", ")": "parenright", "%": "percent", "~": "asciitilde"}

def sync(t=0.02): X.XSync(d, 0); time.sleep(t)
origin = [0, 0]


def within(title):
    """Count coordinates from the top left of the newest window with this title."""
    if title == "root": origin[:] = [0, 0]; return
    import gi
    gi.require_version("Wnck", "3.0"); gi.require_version("Gtk", "3.0")
    from gi.repository import Gtk, Wnck
    Gtk.init([]); s = Wnck.Screen.get_default(); s.force_update()
    hits = [w for w in s.get_windows_stacked() if title == w.get_name()] or [w for w in s.get_windows_stacked() if title in w.get_name()]
    if not hits: sys.exit("xdrive: no window called " + title)
    if not hits[-1].is_active(): hits[-1].activate(int(time.time())); s.force_update(); time.sleep(.3)
    origin[:] = hits[-1].get_client_window_geometry()[:2]


def move(x, y): T.XTestFakeMotionEvent(d, -1, int(float(x) + origin[0]), int(float(y) + origin[1]), 0); sync()
def button(b, down): T.XTestFakeButtonEvent(d, int(b), down, 0); sync()
def code(name):
    s = ord(name) if len(name) == 1 else X.XStringToKeysym(name.encode())
    if not s: sys.exit("unknown key " + name)
    return X.XKeysymToKeycode(d, s), s
def key(c, down): T.XTestFakeKeyEvent(d, c, down, 0); sync(0.008)
def combo(s):
    parts = s.split("+") if s != "+" else ["plus"]
    ks = [code(MOD.get(p.lower(), p))[0] for p in parts]
    for k in ks: key(k, 1)
    for k in reversed(ks): key(k, 0)
def typ(s):
    sh = code("Shift_L")[0]
    for ch in s:
        c, sym = code(CH.get(ch, ch))
        shifted = X.XkbKeycodeToKeysym(d, c, 0, 0) != sym
        if shifted: key(sh, 1)
        key(c, 1); key(c, 0)
        if shifted: key(sh, 0)

def run(a):
    c = a[0]
    if c == "in": within(" ".join(a[1:]))
    elif c == "move": move(a[1], a[2])
    elif c in ("click", "dclick"):
        move(a[1], a[2]); b = a[3] if len(a) > 3 else 1
        for _ in range(2 if c == "dclick" else 1): button(b, 1); button(b, 0)
    elif c in ("down", "up"): button(a[1] if len(a) > 1 else 1, c == "down")
    elif c == "drag":
        x1, y1, x2, y2 = map(int, a[1:5]); b = a[5] if len(a) > 5 else 1
        move(x1, y1); button(b, 1)
        for i in range(1, 13): move(x1 + (x2 - x1) * i / 12, y1 + (y2 - y1) * i / 12)
        time.sleep(0.05); button(b, 0)
    elif c == "key": combo(a[1])
    elif c == "keydown": key(code(MOD.get(a[1].lower(), a[1]))[0], 1)
    elif c == "keyup": key(code(MOD.get(a[1].lower(), a[1]))[0], 0)
    elif c == "type": typ(" ".join(a[1:]))
    elif c == "sleep": sync(); time.sleep(float(a[1]))
    else: sys.exit("xdrive: unknown command " + c)

cur = []
for a in sys.argv[1:] + [","]:
    if a == ",":
        if cur: run(cur)
        cur = []
    else: cur.append(a)
sync(0.05)
