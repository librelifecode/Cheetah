"""What the parts of the desktop hand over to the ones that replace them, when it is reloaded.

Each part writes down what only it knows, such as the open Finder windows, in the folder for running
programs, which nobody else can read and which is in memory. Its successor reads that once."""
import json
import os
import shutil
import time

from gi.repository import Gio, GLib

FRESH = 60                                                          # seconds: anything older is from a reload that came to nothing
XML = """<node><interface name="org.cheetah.Part"><method name="Keep"><arg name="busy" type="s" direction="out"/></method></interface></node>"""


def folder(): return os.path.join(GLib.get_user_runtime_dir(), "cheetah-reload")


def put(name, what):
    os.makedirs(folder(), mode=0o700, exist_ok=True)
    f = os.path.join(folder(), name)
    with open(os.open(f, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as h: json.dump(dict(when=time.time(), what=what), h)


def take(name):
    """What was put there, once, or None."""
    f = os.path.join(folder(), name)
    try:
        with open(f) as h: d = json.load(h)
        os.unlink(f)
        return d["what"] if 0 <= time.time() - d["when"] < FRESH else None
    except (OSError, ValueError, KeyError, TypeError): return None


def clear(): shutil.rmtree(folder(), ignore_errors=True)


def listen(bus, path, keep):
    """keep() writes things down. It may give a reason why this is a bad moment."""
    def call(con, sender, path, iface, method, args, inv):
        try: busy = keep() or ""
        except Exception as e: print("keeping things for the reload:", e); busy = ""        # a reload that forgets something is better than none
        inv.return_value(GLib.Variant("(s)", (busy,)))
    bus.register_object(path, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call, None, None)
