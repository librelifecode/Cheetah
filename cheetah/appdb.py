"""Installed applications: which windows belong to which, and how to start them."""
import os

from gi.repository import Gdk, Gio, GLib, Gtk

from . import iconthemes
from .config import conf

CATEGORIES = [("Accessories", "applications-accessories", {"Utility"}), ("Development", "applications-development", {"Development"}), ("Education", "applications-science", {"Education", "Science"}),
              ("Games", "applications-games", {"Game"}), ("Graphics", "applications-graphics", {"Graphics"}), ("Internet", "applications-internet", {"Network"}),
              ("Multimedia", "applications-multimedia", {"AudioVideo", "Audio", "Video"}), ("Office", "applications-office", {"Office"}),
              ("System", "applications-system", {"System", "Settings"}), ("Other", "applications-other", set())]

UTILITIES = ("org.cheetah.Terminal.desktop", "org.cheetah.ProcessViewer.desktop", "org.cheetah.DiskUsage.desktop", "org.gnome.Logs.desktop", "org.gnome.DiskUtility.desktop", "hardinfo2.desktop",
             "org.gnome.Nettool.desktop", "gnome-nettool.desktop", "system-config-printer.desktop", "org.cheetah.Grab.desktop", "org.cheetah.KeyCaps.desktop",
             "org.cheetah.Expander.desktop")
UTIL_CATS = {"System", "Settings", "Monitor", "TerminalEmulator", "HardwareSettings", "PackageManager", "FileTools", "Archiving"}


TOP = {"org.cheetah.Finder.desktop", "org.cheetah.Preferences.desktop", "org.cheetah.Launchpad.desktop", "org.gnome.Chess.desktop"}


def category(a):
    """Utilities, Games or None: where a program goes in Launchpad and the Applications folder."""
    if a.get_id() in TOP: return None
    if a.get_id() in UTILITIES: return "Utilities"
    cats = set((a.get_categories() or "").split(";"))
    if "Game" in cats: return "Games"
    if cats & UTIL_CATS: return "Utilities"
    return None


def base(app_id): return app_id[:-8] if app_id.endswith(".desktop") else app_id


class AppDB:
    def __init__(self):
        self.listeners = []
        self._monitor = Gio.AppInfoMonitor.get()
        self._monitor.connect("changed", lambda *a: self.reload())
        self.load()

    def reload(self):
        self.load()
        iconthemes.browser(); Gtk.IconTheme.get_default().rescan_if_needed()      # there may be another default web browser
        for fn in list(self.listeners): fn()

    def load(self):
        self.by_id, self.by_class = {}, {}
        for a in Gio.AppInfo.get_all():
            i = a.get_id()
            if not i: continue
            self.by_id[i] = a
        # the visible entries win over hidden helpers with the same names
        for a in sorted(self.by_id.values(), key=lambda a: not a.should_show()):
            b = base(a.get_id())
            exe = os.path.basename(a.get_executable() or "")
            for key in (a.get_startup_wm_class(), b, b.split(".")[-1] if b.count(".") >= 2 else None, exe if exe not in ("sh", "env", "python3", "flatpak", "snap") else None):
                if key: self.by_class.setdefault(key.lower(), a)

    def visible(self):
        return sorted((a for a in self.by_id.values() if a.should_show()), key=lambda a: a.get_name().lower())

    def categories(self):
        """[(name, icon, [app, ...])], empty groups left out."""
        out = {n: [] for n, _, _ in CATEGORIES}
        for a in self.visible():
            cats = set((a.get_categories() or "").split(";"))
            for n, _, want in CATEGORIES:
                if cats & want or not want: out[n].append(a); break
        return [(n, i, out[n]) for n, i, _ in CATEGORIES if out[n]]

    def get(self, app_id): return self.by_id.get(app_id) or self.by_id.get(app_id + ".desktop")

    def match(self, res_class, res_name=""):
        for k in (res_name, res_class):
            if k and k.lower() in self.by_class: return self.by_class[k.lower()]
        k = (res_class or "").lower().replace(" ", "-")
        return self.by_class.get(k)

    def search(self, text):
        t = text.lower().strip()
        if not t: return []
        hits = []
        for a in self.visible():
            n, g, k = a.get_name().lower(), (a.get_generic_name() or "").lower(), " ".join(a.get_keywords() or []).lower()
            exe = os.path.basename(a.get_executable() or "").lower()
            s = 0 if n.startswith(t) else 1 if any(w.startswith(t) for w in n.split()) else 2 if t in n else 3 if exe.startswith(t) else 4 if t in g or t in k else None
            if s is not None: hits.append((s, n, a))
        return [a for _, _, a in sorted(hits, key=lambda h: h[:2])]


_db = None


def db():
    global _db
    if _db is None: _db = AppDB()
    return _db


def launch(app, files=(), uris=None):
    """Start an app with startup notification; remembers it as recent."""
    ctx = Gdk.Display.get_default().get_app_launch_context()
    ctx.set_timestamp(Gtk.get_current_event_time() or 0)
    for v in ("CHEETAH_SESSION_PID", "DESKTOP_AUTOSTART_ID"): ctx.unsetenv(v)
    try:
        if uris is None: uris = [f if "://" in f else Gio.File.new_for_path(f).get_uri() for f in files]
        app.launch_uris(uris, ctx) if uris else app.launch([], ctx)
    except GLib.Error as e:
        print("could not launch %s: %s" % (app.get_name(), e.message))
        return False
    if app.get_id(): remember(app.get_id())
    return True


def window_action(app):
    """The entry of the program's own menu that makes another window, or None. Private windows are not what is meant."""
    if not hasattr(app, "list_actions"): return None
    have = {a.lower().replace("-", "").replace("_", ""): a for a in app.list_actions()}
    return next((have[k] for k in ("newwindow", "newemptywindow", "openwindow", "new") if k in have), None)


def new_window(app):
    """Another window of a program: by its own menu, or else by starting it once more."""
    act = window_action(app)
    if not act: return launch(app)
    ctx = Gdk.Display.get_default().get_app_launch_context()
    ctx.set_timestamp(Gtk.get_current_event_time() or 0)
    for v in ("CHEETAH_SESSION_PID", "DESKTOP_AUTOSTART_ID"): ctx.unsetenv(v)
    app.launch_action(act, ctx); remember(app.get_id())
    return True


def recent():
    return [a for a in (db().get(i) for i in conf.get("session", "recent_apps", "").split(";") if i) if a]


def remember(app_id):
    if app_id.startswith("org.cheetah.Finder"): return
    old = [i for i in conf.get("session", "recent_apps", "").split(";") if i]
    new = [app_id] + [i for i in old if i != app_id]
    if new[:30] != old: conf.set("session", "recent_apps", ";".join(new[:30]))


def default_for(kind):
    """The user's web browser, mail program or terminal, if there is one."""
    if kind == "web": return Gio.AppInfo.get_default_for_uri_scheme("https") or Gio.AppInfo.get_default_for_type("text/html", False)
    if kind == "mail": return Gio.AppInfo.get_default_for_uri_scheme("mailto")
    return db().get("org.cheetah.Terminal.desktop")


def initial_dock():
    out = ["org.cheetah.%s.desktop" % n for n in ("Finder", "Launchpad", "Sherlock", "Player", "TextEdit", "Preview", "Calculator")]
    if db().get("libreoffice-writer.desktop"): out.append("libreoffice-writer.desktop")
    return out + ["org.cheetah.Terminal.desktop", "org.cheetah.Preferences.desktop"]
