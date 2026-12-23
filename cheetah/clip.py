"""Putting things on the clipboard in several formats at once.

GTK 3 cannot set custom clipboard data from Python, so a hidden widget owns the selection."""
from .ui import Gdk, Gtk

COPIED = "x-special/gnome-copied-files"                             # what file managers use: copy or cut, then the addresses
TEXT = ("UTF8_STRING", "text/plain;charset=utf-8", "text/plain", "STRING", "TEXT")

_owner, _data, _lost = None, {}, None


def offer(formats, lost=None):
    """Own the clipboard with {target: bytes}. lost() is called when somebody else takes it."""
    global _owner, _data, _lost
    if _owner is None:
        _owner = Gtk.Invisible()

        def get(w, sel, info, t):
            b = _data.get(sel.get_target().name())
            if b is not None: sel.set(sel.get_target(), 8, b)

        def cleared(w, e):
            global _data, _lost
            if e.selection != Gdk.SELECTION_CLIPBOARD: return False
            fn, _lost, _data = _lost, None, {}
            if fn: fn()
            return False
        _owner.connect("selection-get", get); _owner.connect("selection-clear-event", cleared)
    old, _data, _lost = _lost, dict(formats), lost
    if old and old != lost: old()
    a = Gdk.SELECTION_CLIPBOARD
    Gtk.selection_clear_targets(_owner, a)
    for t in _data: Gtk.selection_add_target(_owner, a, Gdk.Atom.intern(t, False), 0)
    Gtk.selection_owner_set(_owner, a, Gtk.get_current_event_time())


def text_formats(text): b = text.encode(); return {t: b for t in TEXT}


def file_formats(uris, text, cut=False):
    return {COPIED: (("cut" if cut else "copy") + "\n" + "\n".join(uris)).encode(), "text/uri-list": "".join(u + "\r\n" for u in uris).encode(), **text_formats(text)}
