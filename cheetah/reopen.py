"""Reopening at login what was open at logout.

At logout the session writes down the Finder windows, which the Finder knows best, and for every other
window its program, its document if it says (_CHEETAH_DOCUMENT), and where it was. At the next login
the programs are started again and each window is put back as it appears."""
import json
import os
import time

from gi.repository import Gio, GLib


# parts of the desktop, and windows that nobody would want back
NOT = ("org.cheetah.Finder.desktop", "org.cheetah.Welcome.desktop", "org.cheetah.About.desktop", "org.cheetah.Sherlock.desktop", "org.cheetah.Launchpad.desktop")
WAIT = 40                                                           # seconds a program may take to show its window


def path(): return os.path.join(GLib.get_user_state_dir(), "cheetah", "reopen.json")


def forget():
    try: os.unlink(path())
    except OSError: pass


class Programs:
    """Which installed program a window belongs to, as appdb.py finds it, without loading GTK."""
    def __init__(self):
        self.by_class = {}
        for a in sorted((a for a in Gio.AppInfo.get_all() if a.get_id()), key=lambda a: not a.should_show()):
            b = a.get_id()[:-8] if a.get_id().endswith(".desktop") else a.get_id()
            exe = os.path.basename(a.get_executable() or "")
            start = a.get_startup_wm_class() if hasattr(a, "get_startup_wm_class") else None
            for key in (start, b, b.split(".")[-1] if b.count(".") >= 2 else None, exe if exe not in ("sh", "env", "python3", "flatpak", "snap") else None):
                if key: self.by_class.setdefault(key.lower(), a)

    def match(self, res_class, res_name=""):
        for k in (res_name, res_class):
            if k and k.lower() in self.by_class: return self.by_class[k.lower()]
        return self.by_class.get((res_class or "").lower().replace(" ", "-"))


def app_id(x11, db, win):
    """The .desktop name of the program a window belongs to, or None."""
    cls = (x11.get(win, "WM_CLASS") or b"").decode("utf-8", "replace").split("\0") + ["", ""]
    a = db.match(cls[1], cls[0])
    return a.get_id() if a and a.get_id() not in NOT else None


def windows(x11, db, main):
    """What to write down about the windows, the one at the back first."""
    out = []
    order = [w for w in x11.get(x11.root, "_NET_CLIENT_LIST_STACKING") or [] if w in main]
    states = {x11.atom("_NET_WM_STATE_" + n): n for n in ("HIDDEN", "MAXIMIZED_VERT", "SKIP_TASKBAR")}
    for w in order or main:
        state = {states.get(s) for s in x11.get(w, "_NET_WM_STATE") or []}
        app = None if "SKIP_TASKBAR" in state else app_id(x11, db, w)
        if not app: continue
        g, f = x11.geometry(w), x11.get(w, "_NET_FRAME_EXTENTS") or [0, 0, 0, 0]
        desk = x11.get(w, "_NET_WM_DESKTOP")
        out.append(dict(app=app, document=x11.text(w, "_CHEETAH_DOCUMENT") or "", at=[g[0] - f[0], g[1] - f[2], g[2], g[3]] if g else None,
                        desktop=desk[0] if desk else None, minimized="HIDDEN" in state, maximized="MAXIMIZED_VERT" in state))
    return out


def save(what):
    os.makedirs(os.path.dirname(path()), mode=0o700, exist_ok=True)
    with open(os.open(path(), os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as h: json.dump(what, h)


def take():
    """What was written down, once, or {}."""
    try:
        with open(path()) as h: d = json.load(h)
    except (OSError, ValueError): d = {}
    forget()
    return d if isinstance(d, dict) else {}


def starts(rows, skip=()):
    """[(app, [files])] for the windows: a program once, with all the documents it had open."""
    out = {}
    for r in rows:
        if r["app"] in skip: continue
        files = out.setdefault(r["app"], [])
        d = r["document"]
        if d and os.path.exists(d) and d not in files: files.append(d)
    return list(out.items())


def pick(rows, app, document):
    """The row that a window which has just appeared belongs to; it is taken out."""
    mine = [r for r in rows if r["app"] == app]
    if not mine: return None
    r = next((r for r in mine if r["document"] == document), mine[0])
    rows.remove(r)
    return r


def place(x11, win, r):
    if r.get("desktop") is not None: x11.message(win, "_NET_WM_DESKTOP", r["desktop"], 2)
    if r.get("maximized"): x11.message(win, "_NET_WM_STATE", 1, "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", 2)
    elif r.get("at"): x11.message(win, "_NET_MOVERESIZE_WINDOW", 0xF00 | 2 << 12, *r["at"])
    if r.get("minimized"): x11.message(win, "WM_CHANGE_STATE", 3)


def put_back(x11, db, rows, launched):
    """Watch for the windows of what was started, and put each where it was."""
    rows, seen, end = list(rows), set(x11.get(x11.root, "_NET_CLIENT_LIST") or []), time.monotonic() + WAIT

    def look():
        for w in x11.get(x11.root, "_NET_CLIENT_LIST") or []:
            if w in seen: continue
            app = app_id(x11, db, w)
            if not app or x11.get(w, "WM_TRANSIENT_FOR"): continue
            seen.add(w)
            if app in launched:
                r = pick(rows, app, x11.text(w, "_CHEETAH_DOCUMENT") or "")
                if r: place(x11, w, r)
        return bool(rows) and time.monotonic() < end
    GLib.timeout_add(300, look)
