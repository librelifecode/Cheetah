"""DVD and Blu-ray for Player.

GStreamer cannot read Blu-ray and does badly with DVDs, so discs are played by libmpv. It draws every frame into
memory here, and Player paints it like any other movie, with its own controls. DiscEngine answers to the same calls
as media.Engine. Disc menus are not shown: the longest title plays, and the others can be chosen.

Protected discs need what Debian does not ship with mpv: libdvdcss for DVDs, and for Blu-ray the keys in
~/.config/aacs/KEYDB.cfg. Cheetah brings neither."""
import ctypes as C
import ctypes.util
import locale
import os
import re
import threading
import urllib.parse

import cairo
from gi.repository import Gio, GLib

from .media import SECOND, clock, fit_in

DVD, BLURAY = "dvd", "bd"


def kind_of(path):
    """DVD, BLURAY or None, for a disc's folder (where it is mounted, or a copy of it)."""
    try: names = {n.upper(): n for n in os.listdir(path)}
    except OSError: return None
    if "BDMV" in names: return BLURAY
    if "VIDEO_TS" in names: return DVD
    return None


def is_image(path): return path.lower().endswith(".iso") and os.path.isfile(path)


def address(kind, where, title=None):
    """The address of a disc in the playlist: kind://where?title=N. where is a device, a folder or an image."""
    return "%s://%s%s" % (kind, urllib.parse.quote(where), "" if title is None else "?title=%d" % title)


def parts(uri):
    """(kind, where, title or None)"""
    kind, _, rest = uri.partition("://")
    where, _, query = rest.partition("?")
    t = query.partition("title=")[2]
    return kind, urllib.parse.unquote(where), int(t) if t.isdigit() else None


def is_disc(uri): return uri.startswith((DVD + "://", BLURAY + "://"))


def image_kind(path):
    """An image says what it is in its directory, near the start of the file."""
    try:
        with open(path, "rb") as f: head = f.read(4 << 20)
    except OSError: return DVD
    return BLURAY if b"BDMV" in head or b"\x00B\x00D\x00M\x00V" in head else DVD


def found(monitor=None):
    """The video discs that are in the computer, as [(name, address)]."""
    out = []
    for m in (monitor or Gio.VolumeMonitor.get()).get_mounts():
        root = m.get_root().get_path()
        kind = root and kind_of(root)
        if not kind: continue
        v = m.get_volume()
        device = v.get_identifier("unix-device") if v else None
        out.append((m.get_name(), address(kind, device or root)))       # the drive itself, which is what decryption wants
    return out


class _Event(C.Structure): _fields_ = [("event_id", C.c_int), ("error", C.c_int), ("userdata", C.c_uint64), ("data", C.c_void_p)]
class _End(C.Structure): _fields_ = [("reason", C.c_int), ("error", C.c_int)]
class _Param(C.Structure): _fields_ = [("type", C.c_int), ("data", C.c_void_p)]


_UPDATE = C.CFUNCTYPE(None, C.c_void_p)
_lib = None


def library():
    """libmpv, or OSError."""
    global _lib
    if _lib: return _lib
    l = C.CDLL(ctypes.util.find_library("mpv") or "libmpv.so.2")
    v, s = C.c_void_p, C.c_char_p
    for name, res, args in (("mpv_create", v, []), ("mpv_initialize", C.c_int, [v]), ("mpv_terminate_destroy", None, [v]),
                            ("mpv_set_option_string", C.c_int, [v, s, s]), ("mpv_set_property_string", C.c_int, [v, s, s]),
                            ("mpv_get_property_string", v, [v, s]), ("mpv_free", None, [v]), ("mpv_command", C.c_int, [v, C.POINTER(s)]),
                            ("mpv_wait_event", C.POINTER(_Event), [v, C.c_double]), ("mpv_error_string", s, [C.c_int]),
                            ("mpv_render_context_create", C.c_int, [C.POINTER(v), v, C.POINTER(_Param)]), ("mpv_render_context_free", None, [v]),
                            ("mpv_render_context_set_update_callback", None, [v, _UPDATE, v]), ("mpv_render_context_update", C.c_uint64, [v]),
                            ("mpv_render_context_render", C.c_int, [v, C.POINTER(_Param)])):
        f = getattr(l, name); f.restype, f.argtypes = res, args
    _lib = l
    return l


class DiscEngine:
    """One mpv for each disc that is loaded; none while stopped."""

    def __init__(self, tell):
        self.tell, self.uri, self.want, self.speed = tell, None, "stopped", 1.0
        self.length, self.can_seek, self.video, self.shape, self.fps = 0, True, False, None, 0.0
        self.picture, self.box, self.coming, self.reading = None, None, None, True
        self.tags, self._loud, self._mute = {}, 1.0, False
        self.mpv = self.render = None
        self._timer, self._pending, self._lock, self._tracks, self._resume = 0, False, threading.Lock(), ([], []), None

    # --- the player inside
    def _get(self, name, otherwise=""):
        if not self.mpv: return otherwise
        p = _lib.mpv_get_property_string(self.mpv, name.encode())
        if not p: return otherwise
        try: return C.string_at(p).decode(errors="replace")
        finally: _lib.mpv_free(p)

    def _number(self, name, otherwise=0.0):
        try: return float(self._get(name, ""))
        except ValueError: return otherwise

    def _set(self, name, value):
        if self.mpv: _lib.mpv_set_property_string(self.mpv, name.encode(), str(value).encode())

    def _do(self, *words):
        if self.mpv: _lib.mpv_command(self.mpv, (C.c_char_p * (len(words) + 1))(*[str(w).encode() for w in words], None))

    def load(self, uri, subtitles=None, parts_=()):
        self._halt(); self.uri, self.want, self.picture = uri, "playing", None
        self.length, self.video, self.shape, self.fps, self.tags, self._tracks = 0, False, None, 0.0, {}, ([], [])
        kind, where, title = parts(uri)
        try: l = library()
        except (OSError, AttributeError): return self._fail("DVD and Blu-ray discs need the package libmpv2.")
        locale.setlocale(locale.LC_NUMERIC, "C")                      # libmpv refuses to start otherwise
        self.mpv = l.mpv_create()
        options = {"vo": "libmpv", "config": "no", "terminal": "no", "input-default-bindings": "no", "keep-open": "yes", "audio-client-name": "Player",
                   "volume-max": "100", "volume": str(round(self._loud * 100)), "mute": "yes" if self._mute else "no", "speed": str(self.speed),
                   "sid": "auto" if self.reading else "no", "hwdec": "auto-copy-safe", ("dvd-device" if kind == DVD else "bluray-device"): where}
        if os.environ.get("CHEETAH_AUDIO_SINK") == "fakesink": options["ao"] = "null"
        for k, v in options.items(): l.mpv_set_option_string(self.mpv, k.encode(), v.encode())
        if l.mpv_initialize(self.mpv) < 0: return self._fail("mpv could not be started.")
        api = C.create_string_buffer(b"sw")
        render = C.c_void_p()
        params = (_Param * 2)(_Param(1, C.cast(api, C.c_void_p)), _Param(0, None))           # MPV_RENDER_PARAM_API_TYPE
        if l.mpv_render_context_create(C.byref(render), self.mpv, params) < 0: return self._fail("mpv cannot draw the picture.")
        self.render = render
        self._update = _UPDATE(self._woken)                           # kept, for mpv holds only its address
        l.mpv_render_context_set_update_callback(self.render, self._update, None)
        at = "dvd://" + ("" if title is None else str(title)) if kind == DVD else "bd://" + ("longest" if title is None else str(title))
        self._do("loadfile", at)
        self._timer = GLib.timeout_add(200, self._poll)
        self.tell("state")

    def _fail(self, text):
        self._halt()
        GLib.idle_add(lambda: self.tell("error", text, False) and False)

    def _why(self):
        kind, where, _ = parts(self.uri)
        if not os.path.exists(where): return "The disc is no longer there."
        if kind == BLURAY: return "This disc could not be played. A protected Blu-ray needs its keys in ~/.config/aacs/KEYDB.cfg, and many newer discs cannot be played at all."
        return "This disc could not be played. A protected DVD needs libdvdcss2, which Debian builds with the package libdvd-pkg."

    def _woken(self, _):
        """On a thread of mpv: only ask the main loop to look."""
        with self._lock:
            if self._pending: return
            self._pending = True
        GLib.idle_add(self._draw, priority=GLib.PRIORITY_HIGH_IDLE)

    def _draw(self, again=False):
        with self._lock: self._pending = False
        if not self.render or not (_lib.mpv_render_context_update(self.render) & 1 or again) or not self.shape: return False
        w, h = fit_in(self.shape, self.box) if self.box else self.shape
        if w > self.shape[0]: w, h = self.shape                         # enlarging is left to the display
        p = self.picture
        if not p or (p.get_width(), p.get_height()) != (w, h): p = cairo.ImageSurface(cairo.FORMAT_RGB24, w, h)
        p.flush(); data = p.get_data()
        size, stride = (C.c_int * 2)(w, h), C.c_size_t(p.get_stride())
        fmt = C.create_string_buffer(b"bgr0")
        pixels = (C.c_char * len(data)).from_buffer(data)
        params = (_Param * 5)(_Param(17, C.cast(size, C.c_void_p)), _Param(18, C.cast(fmt, C.c_void_p)), _Param(19, C.cast(C.pointer(stride), C.c_void_p)),
                              _Param(20, C.cast(pixels, C.c_void_p)), _Param(0, None))        # size, format, stride, pointer
        _lib.mpv_render_context_render(self.render, params)
        del pixels
        p.mark_dirty(); self.picture = p
        self.tell("frame")
        return False

    def _poll(self):
        if not self.mpv: self._timer = 0; return False
        while True:
            e = _lib.mpv_wait_event(self.mpv, 0).contents
            if e.event_id == 0: break
            if e.event_id == 7 and C.cast(e.data, C.POINTER(_End)).contents.reason == 4:          # the end of the file, by an error
                why = self._why(); self._halt(); self.tell("error", why, False); return False
        n = int(self._number("duration") * SECOND)
        w, h = int(self._number("video-params/dw")), int(self._number("video-params/dh"))
        fresh = bool(w and h and (w, h) != self.shape)
        if fresh: self.shape, self.video, self.fps = (w, h), True, self._number("container-fps")
        tracks = self._read_tracks()
        if tracks != self._tracks: self._tracks = tracks; self.tell("tracks")
        if n and (n != self.length or fresh):
            self.length = n; self.tell("measured")
            if self._resume is not None: ns, self._resume = self._resume, None; self.seek(ns)
        if fresh: self.tell("shape"); self._draw(True)
        if self._get("eof-reached") == "yes" and self.want == "playing": self.tell("ended")
        return True

    def _read_tracks(self):
        out = {"audio": [], "sub": []}
        for i in range(int(self._number("track-list/count"))):
            kind = self._get("track-list/%d/type" % i)
            if kind not in out: continue
            name = self._get("track-list/%d/title" % i) or _language(self._get("track-list/%d/lang" % i))
            out[kind].append((self._get("track-list/%d/id" % i), name or "Track %d" % (len(out[kind]) + 1)))
        return out["audio"], out["sub"]

    # --- commands, as media.Engine has them
    def _halt(self):
        if self._timer: GLib.source_remove(self._timer); self._timer = 0
        render, self.render = self.render, None
        if render: _lib.mpv_render_context_free(render)
        mpv, self.mpv = self.mpv, None
        if mpv: _lib.mpv_terminate_destroy(mpv)
        self.want = "stopped"

    def expect(self, uri): self._halt(); self.uri = uri
    def play(self):
        if self.mpv and self._get("eof-reached") == "yes": self.seek(0)
        self.want = "playing"; self._set("pause", "no")
    def pause(self): self.want = "paused"; self._set("pause", "yes")
    def stop(self): self._halt(); self.length, self.picture, self.video = 0, None, False
    def close(self): self.stop(); self.uri = None; self.tell = lambda *a: None
    def position(self): return int(self._number("time-pos") * SECOND)

    def seek(self, ns, exact=True):
        ns = int(max(0, min(ns, self.length or ns)))
        if self.mpv and not self.length: self._resume = ns            # asked for before the disc is read
        elif self.want != "stopped": self._do("seek", "%.3f" % (ns / SECOND), "absolute+exact" if exact else "absolute+keyframes")
        return ns

    def scrub(self, ns): self._set("pause", "yes"); return self.seek(ns, False)

    def end_scrub(self, ns):
        ns = self.seek(ns)
        if self.want == "playing": self._set("pause", "no")
        return ns

    def frame(self, by): self.want = "paused"; self._do("frame-step" if by > 0 else "frame-back-step")
    def set_speed(self, v): self.speed = v; self._set("speed", v)
    def set_volume(self, v): self._loud = v; self._set("volume", round(v * 100))
    def set_mute(self, on): self._mute = on; self._set("mute", "yes" if on else "no")
    def watch_levels(self, on): pass

    def show_in(self, w, h):
        if (w, h) != self.box and w > 1 and h > 1: self.box = w, h; self._draw(True)

    def tracks(self, kind): return [n for _, n in self._tracks[0 if kind == "audio" else 1]]

    def track(self, kind):
        have = self._tracks[0 if kind == "audio" else 1]
        on = self._get("aid" if kind == "audio" else "sid")
        return next((i for i, (n, _) in enumerate(have) if n == on), -1)

    def pick_track(self, kind, n):
        have = self._tracks[0 if kind == "audio" else 1]
        if kind == "text": self.reading = n >= 0
        self._set("aid" if kind == "audio" else "sid", have[n][0] if 0 <= n < len(have) else "no")
        self.tell("frame")

    def open_subtitles(self, path): self._do("sub-add", path)
    def line(self): return ""                                         # mpv draws subtitles into the picture itself

    # --- chapters and titles
    def chapters(self): return int(self._number("chapter-list/count"))
    def chapter(self): return int(self._number("chapter", -1))

    def go_chapter(self, by):
        """False when there is no chapter that way."""
        to = self.chapter() + by
        if not 0 <= to < self.chapters(): return False
        self._set("chapter", to)
        return True

    def titles(self):
        """The names of the titles on the disc, the first is number 0; mpv calls them editions."""
        return [_title(i, self._get("edition-list/%d/title" % i)) for i in range(int(self._number("edition-list/count")))]


def _title(i, said):
    """mpv says "title: 2 (00:01:10.000)"; the menu says "Title 2 (1:10)"."""
    m = re.search(r"\((\d+):(\d+):(\d+)", said)
    return "Title %d" % (i + 1) + (" (%s)" % clock((int(m[1]) * 3600 + int(m[2]) * 60 + int(m[3])) * SECOND) if m else "")


def _language(code):
    if not code: return ""
    try:
        import gi
        gi.require_version("GstTag", "1.0")
        from gi.repository import GstTag
        return GstTag.tag_get_language_name(code) or code
    except (ImportError, ValueError): return code
