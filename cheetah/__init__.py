"""Cheetah: a small desktop environment with an early-2001 finish."""
import os

import gi

for _n, _v in (("Gtk", "3.0"), ("Gdk", "3.0"), ("GdkX11", "3.0"), ("GdkPixbuf", "2.0"), ("PangoCairo", "1.0")):
    try: gi.require_version(_n, _v)
    except ValueError: pass                                         # not needed by every program

VERSION = "1.4.5-r1"
HERE = os.path.dirname(os.path.abspath(__file__))


def data_path(*parts):
    """A file from the installed share/cheetah folder or the source tree."""
    for base in (os.environ.get("CHEETAH_DATA"), os.path.join(HERE, "..", "data"), os.path.join(HERE, "..", "..", "..", "share", "cheetah"), "/usr/local/share/cheetah", "/usr/share/cheetah"):
        if base:
            p = os.path.normpath(os.path.join(base, *parts))
            if os.path.exists(p): return p
    return os.path.join("/usr/share/cheetah", *parts)
