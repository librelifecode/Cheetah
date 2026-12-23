"""A short look inside an archive, for the column view's preview and Show Info."""
import os
import threading

from .. import archives
from ..ui import GLib, Gtk, Pango, button, human_size, label, spawn, vbox

SHOWN = 14


def archive_peek(path, width=230):
    """A box that fills itself with the first names in the archive."""
    head = label("Looking inside…", "aqua-small", x=0)
    names = vbox(spacing=1)
    more = button("Show Contents…", lambda: spawn("cheetah-expander", "--show", path))
    box = vbox(head, names, more, spacing=5)
    box.set_size_request(width, -1)

    def go():
        try: res, err = archives.list_entries(path), None
        except archives.NeedPassword: res, err = None, "The list of contents is protected by a password."
        except (archives.Trouble, OSError) as e: res, err = None, str(e)
        GLib.idle_add(show, res, err)

    def show(res, err):
        if err: head.set_text(err[:200]); head.set_line_wrap(True); return False
        n, total, locked = archives.summary(res)
        head.set_text("Contains %d file%s, %s%s" % (n, "" if n == 1 else "s", human_size(total), " (locked)" if locked else ""))
        top = sorted((e for e in res if "/" not in e.name), key=lambda e: (not e.is_dir, e.name.casefold()))
        for e in top[:SHOWN]:
            names.pack_start(label(("▸ " if e.is_dir else "   ") + e.name, "aqua-small", x=0, ellipsize=Pango.EllipsizeMode.MIDDLE, max_width_chars=34), False, False, 0)
        if len(top) > SHOWN: names.pack_start(label("   and %d more…" % (len(top) - SHOWN), "aqua-small", "dim-label", x=0), False, False, 0)
        names.show_all()
        return False
    threading.Thread(target=go, daemon=True).start()
    return box
