"""Icons as cairo surfaces, and thumbnails made in the background and shared
with other programs through ~/.cache/thumbnails."""
import glob
import hashlib
import os
import shlex
import subprocess
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor

import cairo

from .. import VERSION
from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk

_icons, _scale = {}, 1
_theme_hook = False


def icon_surface(icon, size, scale=1):
    """The themed icon at exactly size logical pixels."""
    global _theme_hook
    if not _theme_hook:
        _theme_hook = True
        Gtk.IconTheme.get_default().connect("changed", lambda *a: _icons.clear())
    key = (icon.to_string() if icon else "", size, scale)
    s = _icons.get(key)
    if s: return s
    t = Gtk.IconTheme.get_default()
    flags = Gtk.IconLookupFlags.FORCE_SIZE
    pb = None
    for g in (icon, Gio.ThemedIcon.new("text-x-generic")):
        info = t.lookup_by_gicon_for_scale(g, size, scale, flags) if g else None
        if info:
            try: pb = info.load_icon(); break
            except GLib.Error: pass
    if pb is None: pb = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, size * scale, size * scale); pb.fill(0)
    s = Gdk.cairo_surface_create_from_pixbuf(pb, scale, None)
    if len(_icons) > 800: _icons.clear()
    _icons[key] = s
    return s


def surface_size(s):
    sx, sy = s.get_device_scale()
    return s.get_width() / sx, s.get_height() / sy


# --- thumbnails
_pool = ThreadPoolExecutor(max_workers=3, thread_name_prefix="thumb")
_busy, _failed, _lock = {}, set(), threading.Lock()
_readable = None
_external = None
LIMIT = 80 << 20


def _cache(uri, kind="large"):
    return os.path.join(GLib.get_user_cache_dir(), "thumbnails", kind, hashlib.md5(uri.encode()).hexdigest() + ".png")


def _load_programs():
    """MIME type -> command, from the thumbnailers other packages install."""
    out = {}
    for d in [GLib.get_user_data_dir()] + GLib.get_system_data_dirs():
        for f in glob.glob(os.path.join(d, "thumbnailers", "*.thumbnailer")):
            k = GLib.KeyFile()
            try:
                k.load_from_file(f, 0)
                cmd = k.get_string("Thumbnailer Entry", "Exec")
                if GLib.find_program_in_path(k.get_string("Thumbnailer Entry", "TryExec") if "TryExec" in k.get_keys("Thumbnailer Entry")[0] else shlex.split(cmd)[0]):
                    for m in k.get_string_list("Thumbnailer Entry", "MimeType"): out.setdefault(m, cmd)
            except (GLib.Error, ValueError): pass
    return out


def can_thumbnail(item):
    global _readable, _external
    if not item.path or item.is_dir or not item.ctype or item.size <= 0 or item.broken: return False
    if _readable is None:
        _readable = {m for f in GdkPixbuf.Pixbuf.get_formats() for m in f.get_mime_types()}
        _external = _load_programs()
    if item.ctype in _readable: return item.size < LIMIT
    return item.ctype in _external or item.ctype == "application/pdf"


def thumbnail(item, size, ready):
    """A pixbuf at most 256 px wide if we have one; otherwise None, and ready()
    runs later on the main loop once it has been made."""
    if "thumb" in item.cache: return item.cache["thumb"]
    if not can_thumbnail(item): item.cache["thumb"] = None; return None
    key = (item.uri, item.mtime, item.size)      # a download can grow within one second
    with _lock:
        if key in _failed: return None
        if key in _busy: _busy[key].append((item, ready)); return None
        _busy[key] = [(item, ready)]

    def done(pb):
        with _lock:
            waiting = _busy.pop(key, [])
            if pb is None: _failed.add(key)
        for it, fn in waiting: it.cache["thumb"] = pb; it.cache.pop("surf", None); fn()
        return False
    _pool.submit(lambda: GLib.idle_add(done, _make(item.uri, item.path, item.mtime, item.ctype)))
    return None


def _state(path):
    """The size and time of a file as they are now, to tell whether it changed while we read it."""
    try: s = os.stat(path)
    except OSError: return -1, -1
    return s.st_size, s.st_mtime_ns


def _valid(file, mtime, size):
    """A thumbnail already on disk, if it is of the file as it is. Versions of Cheetah up to 1.5.1 wrote no
    size and could keep a picture of half a download, so theirs are made again; others may leave it out."""
    try: pb = GdkPixbuf.Pixbuf.new_from_file(file)
    except GLib.Error: return None
    if pb.get_option("tEXt::Thumb::MTime") != str(mtime): return None
    kept = pb.get_option("tEXt::Thumb::Size")
    if kept is not None: return pb if kept == str(size) else None
    return None if (pb.get_option("tEXt::Software") or "").startswith("Cheetah ") else pb


def _make(uri, path, mtime, ctype):
    try:
        before = _state(path)
        for kind in ("large", "x-large"):
            c = _cache(uri, kind)
            if os.path.exists(c):
                pb = _valid(c, mtime, before[0])
                if pb: return pb
        if path.startswith(os.path.join(GLib.get_user_cache_dir(), "thumbnails")): return GdkPixbuf.Pixbuf.new_from_file(path)
        pb = None
        if ctype in _readable:
            _, w, h = GdkPixbuf.Pixbuf.get_file_info(path)
            if w * h > 120e6: return None                          # too big to decode for a preview
            pb = GdkPixbuf.Pixbuf.new_from_file_at_size(path, 256, 256) if max(w, h) > 256 else GdkPixbuf.Pixbuf.new_from_file(path)
            pb = pb.apply_embedded_orientation()
        else: pb = _run(uri, path, ctype)
        if pb is None or _state(path) != before: return pb     # still being written: show it, but do not keep it
        out = _cache(uri)
        os.makedirs(os.path.dirname(out), mode=0o700, exist_ok=True)
        tmp = "%s.%d-%d" % (out, os.getpid(), threading.get_ident())
        pb.savev(tmp, "png", ["tEXt::Thumb::URI", "tEXt::Thumb::MTime", "tEXt::Thumb::Size", "tEXt::Software"], [uri, str(mtime), str(before[0]), "Cheetah " + VERSION])
        os.chmod(tmp, 0o600)
        os.replace(tmp, out)
        return pb
    except (GLib.Error, OSError, TypeError): return None


def _run(uri, path, ctype):
    with tempfile.TemporaryDirectory(prefix="cheetah-thumb") as d:
        out = os.path.join(d, "t.png")
        cmd = _external.get(ctype)
        if cmd:
            sub = {"%i": path, "%u": uri, "%o": out, "%s": "256", "%%": "%"}
            argv = [sub.get(a, a.replace("%s", "256")) for a in shlex.split(cmd)]
        else: argv = ["pdftoppm", "-png", "-singlefile", "-scale-to", "256", path, out[:-4]]
        try: subprocess.run(argv, timeout=25, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        except (OSError, subprocess.TimeoutExpired): return None
        return GdkPixbuf.Pixbuf.new_from_file_at_size(out, 256, 256) if os.path.exists(out) else None


def item_surface(item, size, scale, ready, thumbs=True):
    """The picture for an item: its thumbnail with a paper edge, or its icon."""
    key = (size, scale, thumbs)
    hit = item.cache.get("surf")
    if hit and hit[0] == key: return hit[1]
    pb = thumbnail(item, size, ready) if thumbs and size >= 32 else None
    if pb: s = _framed(pb, size, scale, item.ctype)
    else: s = icon_surface(item.icon, size, scale)
    mark = item.emblem()
    if mark: s = _marked(s, mark, size, scale)
    item.cache["surf"] = (key, s)
    return s


def _framed(pb, size, scale, ctype):
    w, h = pb.get_width(), pb.get_height()
    k = min((size - 4) / w, (size - 4) / h, 1)
    dw, dh = max(1, w * k), max(1, h * k)
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, size * scale, size * scale)
    s.set_device_scale(scale, scale)
    cr = cairo.Context(s)
    x, y = round((size - dw) / 2), round((size - dh) / 2)
    if not ctype.startswith("image/svg") and min(dw, dh) > 12:
        cr.set_source_rgba(0, 0, 0, .28); cr.rectangle(x - 1, y, dw + 2, dh + 2); cr.fill()
        cr.set_source_rgb(1, 1, 1); cr.rectangle(x - 1, y - 1, dw + 2, dh + 2); cr.fill()
        cr.set_source_rgba(0, 0, 0, .35); cr.set_line_width(1); cr.rectangle(x - 1.5, y - 1.5, dw + 3, dh + 3); cr.stroke()
    cr.translate(x, y); cr.scale(dw / w, dh / h)
    Gdk.cairo_set_source_pixbuf(cr, pb, 0, 0)
    cr.get_source().set_filter(cairo.FILTER_GOOD)
    cr.paint()
    return s


def _marked(src, mark, size, scale):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, size * scale, size * scale)
    s.set_device_scale(scale, scale)
    cr = cairo.Context(s)
    w, h = surface_size(src)
    cr.set_source_surface(src, (size - w) / 2, (size - h) / 2); cr.paint()
    b = max(9, size * .3)
    cr.translate(1, size - b - 1); cr.scale(b / 12, b / 12)
    if mark == "alias":                                            # the small curved arrow
        cr.move_to(1.5, 11); cr.curve_to(1, 6, 4, 3.4, 7, 3.6); cr.line_to(7, .8); cr.line_to(11.6, 5.2); cr.line_to(7, 9.4); cr.line_to(7, 6.6); cr.curve_to(4.6, 6.4, 3, 8, 1.5, 11); cr.close_path()
        cr.set_source_rgb(1, 1, 1); cr.set_line_width(2.4); cr.set_line_join(cairo.LINE_JOIN_ROUND); cr.stroke_preserve()
        cr.set_source_rgb(.1, .1, .12); cr.fill()
    else:                                                           # a padlock
        cr.set_line_width(1.5); cr.arc(6, 5, 2.6, 3.14, 0); cr.set_source_rgb(.35, .35, .4); cr.stroke()
        cr.rectangle(2, 5, 8, 6.4); cr.set_source_rgb(.93, .72, .2); cr.fill_preserve(); cr.set_source_rgb(.45, .32, .05); cr.set_line_width(.8); cr.stroke()
    return s
