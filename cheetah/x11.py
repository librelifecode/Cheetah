"""The few X11 calls GDK does not offer, through ctypes on a private connection."""
import ctypes
import ctypes.util

_x = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
_P, _UL, _L, _I = ctypes.c_void_p, ctypes.c_ulong, ctypes.c_long, ctypes.c_int
_x.XOpenDisplay.restype = _P
_x.XDefaultRootWindow.argtypes, _x.XDefaultRootWindow.restype = [_P], _UL
_x.XInternAtom.argtypes, _x.XInternAtom.restype = [_P, ctypes.c_char_p, _I], _UL
_x.XGetWindowProperty.argtypes = [_P, _UL, _UL, _L, _L, _I, _UL, ctypes.POINTER(_UL), ctypes.POINTER(_I), ctypes.POINTER(_UL), ctypes.POINTER(_UL), ctypes.POINTER(_P)]
_x.XChangeProperty.argtypes = [_P, _UL, _UL, _UL, _I, _I, _P, _I]
_x.XDeleteProperty.argtypes = [_P, _UL, _UL]
_x.XFree.argtypes = [_P]
_x.XSync.argtypes = [_P, _I]
_x.XSendEvent.argtypes = [_P, _UL, _I, _L, _P]
_x.XKillClient.argtypes = [_P, _UL]
_x.XSetWindowBackground.argtypes = [_P, _UL, _UL]
_x.XTranslateCoordinates.argtypes = [_P, _UL, _UL, _I, _I, ctypes.POINTER(_I), ctypes.POINTER(_I), ctypes.POINTER(_UL)]
_x.XGetGeometry.argtypes = [_P, _UL, ctypes.POINTER(_UL)] + [ctypes.POINTER(_I)] * 2 + [ctypes.POINTER(ctypes.c_uint)] * 4
_HANDLER = ctypes.CFUNCTYPE(_I, _P, _P)
_x.XSetErrorHandler.argtypes, _x.XSetErrorHandler.restype = [_P], _P
_quiet = _HANDLER(lambda d, e: 0)
_dpy = _x.XOpenDisplay(None)
root = _x.XDefaultRootWindow(_dpy) if _dpy else 0
_atoms = {}


class _trap:
    """Windows come and go; errors on this connection are never fatal."""
    def __enter__(self): self.old = _x.XSetErrorHandler(ctypes.cast(_quiet, _P))
    def __exit__(self, *a):
        _x.XSync(_dpy, 0)
        _x.XSetErrorHandler(self.old)


def atom(name):
    if name not in _atoms: _atoms[name] = _x.XInternAtom(_dpy, name.encode(), 0)
    return _atoms[name]


def get(win, name):
    """A property as bytes (format 8) or a list of ints (format 32), or None."""
    if not _dpy or not win: return None
    t, f, n, left, p = _UL(), _I(), _UL(), _UL(), _P()
    with _trap():
        r = _x.XGetWindowProperty(_dpy, win, atom(name), 0, 1 << 20, 0, 0, t, f, n, left, p)
    if r or not p or not n.value:
        if p: _x.XFree(p)
        return None
    if f.value == 8: v = ctypes.string_at(p, n.value)
    elif f.value == 32: v = [x & 0xFFFFFFFF for x in ctypes.cast(p, ctypes.POINTER(_UL))[:n.value]]
    else: v = None
    _x.XFree(p)
    return v


def text(win, name):
    v = get(win, name)
    return v.split(b"\0")[0].decode("utf-8", "replace") if isinstance(v, bytes) else None


def set_longs(win, name, values, kind="CARDINAL"):
    if not _dpy: return
    a = (_UL * len(values))(*values)
    with _trap(): _x.XChangeProperty(_dpy, win, atom(name), atom(kind), 32, 0, ctypes.cast(a, _P), len(values))


def set_text(win, name, value):
    if not _dpy or not win: return
    b = value.encode("utf-8", "surrogateescape")
    with _trap(): _x.XChangeProperty(_dpy, win, atom(name), atom("UTF8_STRING"), 8, 0, ctypes.cast(ctypes.c_char_p(b), _P), len(b))


def delete(win, name):
    if _dpy:
        with _trap(): _x.XDeleteProperty(_dpy, win, atom(name))


class _ClientMessage(ctypes.Structure):
    _fields_ = [("type", _I), ("serial", _UL), ("send_event", _I), ("display", _P), ("window", _UL), ("message_type", _UL), ("format", _I), ("data", _L * 5), ("pad", _L * 12)]


def message(win, name, *data):
    """Send a client message about win to the window manager."""
    if not _dpy: return
    d = [atom(x) if isinstance(x, str) else int(x) for x in data] + [0] * 5
    m = _ClientMessage(33, 0, 1, _dpy, win, atom(name), 32, (_L * 5)(*d[:5]))
    with _trap(): _x.XSendEvent(_dpy, root, 0, (1 << 19) | (1 << 20), ctypes.byref(m))


def press(*keys):
    """Type a combination such as "Control_L", "v" into whatever has the keyboard. False if that is not possible."""
    try: t = ctypes.CDLL("libXtst.so.6")
    except OSError: return False
    if not _dpy: return False
    t.XTestFakeKeyEvent.argtypes = [_P, ctypes.c_uint, _I, _UL]
    _x.XStringToKeysym.restype = _UL; _x.XStringToKeysym.argtypes = [ctypes.c_char_p]
    _x.XKeysymToKeycode.restype = ctypes.c_ubyte; _x.XKeysymToKeycode.argtypes = [_P, _UL]
    codes = [_x.XKeysymToKeycode(_dpy, _x.XStringToKeysym(k.encode())) for k in keys]
    if not all(codes): return False
    for c in codes: t.XTestFakeKeyEvent(_dpy, c, 1, 0)
    for c in reversed(codes): t.XTestFakeKeyEvent(_dpy, c, 0, 0)
    _x.XSync(_dpy, 0)
    return True


def kill(win):
    with _trap(): _x.XKillClient(_dpy, win)


def set_strut(win, screen_w, screen_h, left=0, right=0, top=0, bottom=0, start=0, end=0):
    v = [left, right, top, bottom] + [0] * 8
    for k, on in enumerate((left, right, top, bottom)):
        if on: v[4 + 2 * k], v[5 + 2 * k] = int(start), int(end)
    set_longs(win, "_NET_WM_STRUT_PARTIAL", [int(x) for x in v])


def set_background(win, pixel):
    with _trap(): _x.XSetWindowBackground(_dpy, win, pixel)


def geometry(win):
    """x, y, w, h on the root window, or None."""
    if not _dpy: return None
    r, c, x, y, w, h, b, d = _UL(), _UL(), _I(), _I(), ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
    with _trap():
        ok = _x.XGetGeometry(_dpy, win, r, x, y, w, h, b, d) and _x.XTranslateCoordinates(_dpy, win, root, 0, 0, x, y, c)
    return (x.value, y.value, w.value, h.value) if ok else None
