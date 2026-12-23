"""Saving pictures in other formats, shared by Preview and the Finder's Convert Image."""
import os

import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, Gio, GLib

# saver name, menu label, extension; only those this computer can write are offered
FORMATS = (("png", "PNG", "png"), ("jpeg", "JPEG", "jpg"), ("webp", "WebP", "webp"), ("tiff", "TIFF", "tiff"), ("bmp", "BMP", "bmp"), ("jxl", "JPEG XL", "jxl"), ("ico", "Icon", "ico"))
LOSSY = {"jpeg", "webp", "jxl"}
EXT = {"jpg": "jpeg", "jpeg": "jpeg", "jpe": "jpeg", "tif": "tiff", "tiff": "tiff", "png": "png", "webp": "webp", "bmp": "bmp", "ico": "ico", "jxl": "jxl"}


def writable():
    can = {f.get_name() for f in GdkPixbuf.Pixbuf.get_formats() if f.is_writable()}
    return [f for f in FORMATS if f[0] in can]


def readable_types():
    return {m for f in GdkPixbuf.Pixbuf.get_formats() for m in f.get_mime_types()}


def kind_for(path):
    return EXT.get(os.path.splitext(path)[1].lower().lstrip("."))


def flat(pb):
    """The picture on white, for formats without transparency."""
    if not pb.get_has_alpha(): return pb
    w, h = pb.get_width(), pb.get_height()
    out = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, w, h)
    out.fill(0xffffffff)
    pb.composite(out, 0, 0, w, h, 0, 0, 1, 1, GdkPixbuf.InterpType.NEAREST, 255)
    return out


def fit_icon(pb):
    """Icons can be at most 256 pixels square."""
    w, h = pb.get_width(), pb.get_height()
    if max(w, h) <= 256: return pb
    k = 256 / max(w, h)
    return pb.scale_simple(max(1, round(w * k)), max(1, round(h * k)), GdkPixbuf.InterpType.HYPER)


def save(pb, path, kind=None, quality=90):
    """Write safely: to a temporary name first, then over the target."""
    kind = kind or kind_for(path)
    if kind not in {f[0] for f in writable()}: raise ValueError("Pictures cannot be saved as “%s”." % (os.path.splitext(path)[1] or kind))
    keys, vals = [], []
    if kind in ("jpeg", "bmp"): pb = flat(pb)
    if kind == "ico": pb = fit_icon(pb)
    if kind in LOSSY: keys, vals = ["quality"], [str(max(1, min(100, int(quality))))]
    if kind == "png": keys, vals = ["compression"], ["6"]
    tmp = os.path.join(os.path.dirname(path) or ".", ".%s.saving" % os.path.basename(path))
    try:
        pb.savev(tmp, kind, keys, vals)
        if os.path.exists(path): os.chmod(tmp, os.stat(path).st_mode & 0o777)
        os.replace(tmp, os.path.realpath(path) if os.path.exists(path) else path)
    finally:
        if os.path.exists(tmp): os.unlink(tmp)


def load(path):
    pb = GdkPixbuf.Pixbuf.new_from_file(path)
    return pb.apply_embedded_orientation() or pb


def free_path(folder, base, ext):
    p = os.path.join(folder, "%s.%s" % (base, ext)); n = 2
    while os.path.lexists(p): p = os.path.join(folder, "%s %d.%s" % (base, n, ext)); n += 1
    return p


def convert(src, kind, quality=90, folder=None):
    """A copy of src in another format beside it (or in folder); returns its path."""
    ext = next(f[2] for f in FORMATS if f[0] == kind)
    base = os.path.splitext(os.path.basename(src))[0]
    out = free_path(folder or os.path.dirname(src), base, ext)
    save(load(src), out, kind, quality)
    return out


def is_picture(content_type):
    return any(Gio.content_type_is_a(content_type, m) for m in readable_types()) and not content_type.startswith("image/svg")


def explain(e): return getattr(e, "message", None) or str(e) or GLib.strerror(0)
