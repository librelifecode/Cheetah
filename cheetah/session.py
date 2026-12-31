"""The Cheetah session: starts the desktop, keeps it running, watches for idleness and ends it politely.

It does not load GTK, so it stays small and nothing that goes wrong in a window
can take the login with it."""
import collections
import ctypes
import ctypes.util
import json
import os
import shutil
import signal
import subprocess
import sys
import time

from gi.repository import Gio, GLib

from . import VERSION, carry, reopen

DRY = bool(os.environ.get("CHEETAH_DRY_RUN"))            # test sessions never sleep, restart or touch the login manager
LOGIN = "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager"
V = GLib.Variant


def log(*a): print("cheetah-session:", *a, file=sys.stderr, flush=True)


def data_dirs():
    """Where Cheetah's themes and icons can be: beside the source, or in the share folder it was installed to."""
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.normpath(os.path.join(here, "..", "data")), "/".join(here.split("/")[:-3]) + "/share"


def environment():
    """Before anything connects to the display or the bus."""
    e = os.environ
    # Cheetah comes first; XFCE after it is for Chromium and Electron programs (Signal, Chrome, VS Code), which only
    # use the keyring under a desktop they know by name, and otherwise fall back to keeping their key in plain text
    e["XDG_CURRENT_DESKTOP"], e["XDG_SESSION_DESKTOP"], e["DESKTOP_SESSION"] = "Cheetah:XFCE", "cheetah", "cheetah"
    e["GTK_OVERLAY_SCROLLING"] = "0"
    from .config import conf                                  # language and formats chosen in System Preferences
    lang, fmt = conf.get("international", "language"), conf.get("international", "formats")
    if lang:
        e["LANG"] = lang; e["LANGUAGE"] = lang.split(".")[0] + ":" + lang.split("_")[0]
        e.pop("LC_ALL", None); e.pop("LC_MESSAGES", None)
    if fmt:
        for k in ("LC_TIME", "LC_NUMERIC", "LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER"): e[k] = fmt
    e.setdefault("QT_QPA_PLATFORMTHEME", "gtk3")
    e.setdefault("XDG_MENU_PREFIX", "gnome-" if os.path.exists("/etc/xdg/menus/gnome-applications.menu") else "")
    if not e["XDG_MENU_PREFIX"]: del e["XDG_MENU_PREFIX"]
    here = os.path.dirname(os.path.abspath(__file__))
    dirs = e.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share"
    for d in data_dirs():                 # run from the source tree, or installed somewhere unusual
        if os.path.isdir(os.path.join(d, "themes", "Cheetah")) and d not in dirs.split(":"): dirs = d + ":" + dirs
    from . import names                                       # Debian's tools under their Mac names, in this session only
    names.refresh(dirs.split(":"))
    if names.folder() not in dirs.split(":"): dirs = names.folder() + ":" + dirs
    e["XDG_DATA_DIRS"] = dirs
    for d in ("../build", "../bin", "../../../bin"):
        p = os.path.normpath(os.path.join(here, d))
        if any(os.path.exists(os.path.join(p, n)) for n in ("cheetah-run", "cheetah-wm")) and p not in e["PATH"].split(":"): e["PATH"] = p + ":" + e["PATH"]
    # GTK 2 and 3 programs hand their menus to the menu bar through this module, where it is installed
    import glob
    if glob.glob("/usr/lib/*/gtk-3.0/modules/libappmenu-gtk-module.so") or glob.glob("/usr/lib64/gtk-3.0/modules/libappmenu-gtk-module.so"):
        m = [x for x in e.get("GTK_MODULES", "").split(":") if x]
        if "appmenu-gtk-module" not in m: e["GTK_MODULES"] = ":".join(m + ["appmenu-gtk-module"])
    if not e.get("DBUS_SESSION_BUS_ADDRESS") and not os.path.exists("%s/bus" % e.get("XDG_RUNTIME_DIR", "/nonexistent")) and shutil.which("dbus-run-session"):
        os.execvp("dbus-run-session", ["dbus-run-session", "--", sys.executable, "-P", "-m", "cheetah.session"] + sys.argv[1:])
    names = [n for n in ("DISPLAY", "XAUTHORITY", "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "XDG_DATA_DIRS", "XDG_CONFIG_DIRS", "GTK_OVERLAY_SCROLLING", "QT_QPA_PLATFORMTHEME", "PATH", "SSH_AUTH_SOCK", "LANG", "LANGUAGE", "LC_TIME", "LC_NUMERIC", "LC_MONETARY", "LC_MEASUREMENT", "LC_PAPER") if n in e]
    if shutil.which("dbus-update-activation-environment"): subprocess.run(["dbus-update-activation-environment"] + ([] if DRY else ["--systemd"]) + names, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class Idle:
    """How long nobody has touched anything, from the X server."""

    class Info(ctypes.Structure): _fields_ = [("window", ctypes.c_ulong), ("state", ctypes.c_int), ("kind", ctypes.c_int), ("since", ctypes.c_ulong), ("idle", ctypes.c_ulong), ("mask", ctypes.c_ulong)]

    def __init__(self):
        from . import x11
        self.dpy, self.root, self.info = x11._dpy, x11.root, self.Info()
        n = ctypes.util.find_library("Xss") or "libXss.so.1"
        try:
            self.lib = ctypes.CDLL(n)
            self.lib.XScreenSaverQueryInfo.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(self.Info)]
        except OSError: self.lib = None; log("no", n, "- the screen saver will not start by itself")
        self.touched = time.monotonic()

    def seconds(self):
        if not self.lib or not self.lib.XScreenSaverQueryInfo(self.dpy, self.root, self.info): return 0
        return min(self.info.idle / 1000, time.monotonic() - self.touched)


class Part:
    """One piece of the desktop. It is started again if it stops, unless it keeps stopping."""

    def __init__(self, session, name, argv, fallback=None):
        self.session, self.name, self.argv, self.fallback, self.proc, self.times, self.wanted = session, name, argv, fallback, None, collections.deque(maxlen=5), True

    def start(self):
        try: self.proc = Gio.Subprocess.new(self.argv, Gio.SubprocessFlags.NONE)
        except GLib.Error as e: log(self.name, "could not be started:", e.message); self.proc = None; self.ended(None, None); return
        self.proc.wait_async(None, self.ended)

    def ended(self, p, r):
        if p is not None and p is not self.proc: return
        self.proc = None
        if not self.wanted: return
        self.times.append(time.monotonic())
        crashes = len([t for t in self.times if t > time.monotonic() - 60])
        log(self.name, "stopped" + (" with signal %d" % p.get_term_sig() if p and p.get_if_signaled() else ""), "- starting it again")
        if crashes >= 3 and self.fallback: self.argv, self.fallback = self.fallback, None; log("trying", " ".join(self.argv))
        if crashes >= 5: log(self.name, "keeps stopping"); self.session.gave_up(self); return
        GLib.timeout_add(120 if crashes < 2 else 1500, lambda: self.wanted and self.start() and False)

    def stop(self):
        self.wanted = False
        if self.proc: self.proc.send_signal(signal.SIGTERM)


SESSION = """<node><interface name='org.cheetah.Session'><method name='End'><arg type='s' direction='in'/></method><method name='Lock'/><method name='Reload'/><property name='Locked' type='b' access='read'/></interface></node>"""
SAVER = """<node><interface name='org.freedesktop.ScreenSaver'><method name='Lock'/><method name='SimulateUserActivity'/><method name='GetActive'><arg type='b' direction='out'/></method><method name='GetActiveTime'><arg type='u' direction='out'/></method><method name='GetSessionIdleTime'><arg type='u' direction='out'/></method><method name='SetActive'><arg type='b' direction='in'/><arg type='b' direction='out'/></method>
<method name='Inhibit'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='out'/></method><method name='UnInhibit'><arg type='u' direction='in'/></method><signal name='ActiveChanged'><arg type='b'/></signal></interface></node>"""
MANAGER = """<node><interface name='org.gnome.SessionManager'><method name='RegisterClient'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='o' direction='out'/></method><method name='UnregisterClient'><arg type='o' direction='in'/></method>
<method name='Inhibit'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='u' direction='out'/></method><method name='Uninhibit'><arg type='u' direction='in'/></method><method name='IsInhibited'><arg type='u' direction='in'/><arg type='b' direction='out'/></method>
<property name='SessionIsActive' type='b' access='read'/><property name='SessionName' type='s' access='read'/></interface></node>"""
CLIENT = """<node><interface name='org.gnome.SessionManager.ClientPrivate'><method name='EndSessionResponse'><arg type='b' direction='in'/><arg type='s' direction='in'/></method><signal name='QueryEndSession'><arg type='u'/></signal><signal name='EndSession'><arg type='u'/></signal><signal name='CancelEndSession'/><signal name='Stop'/></interface></node>"""


class Session:
    def __init__(self, before=None):
        """before: what the session knew that this one takes over from, if the desktop is being reloaded."""
        from .config import conf
        from . import x11
        self.conf, self.x11, self.loop = conf, x11, GLib.MainLoop()
        self.inhibitors, self.cookie, self.watches, self.clients = {}, int(time.time()) % 100000, {}, 0
        self.locker, self.locked, self.lock_wanted, self.ready, self.saver_since = None, False, False, [], 0
        self.guard, self.lid_guard, self.button_guard, self.lid_closed, self.path = None, None, None, False, None
        self.greeter = None
        self.children, self.ending, self.asleep, self.held, self.sys = [], False, False, None, None
        self.before, self.again = before, False

    # --- starting
    def run(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.bus.set_exit_on_close(False); self.bus.connect("closed", lambda *a: self.leave())     # take the desktop down too
        ask = lambda: self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName", V("(su)", ("org.cheetah.Session", 4)), None, 0, -1, None).unpack()[0] == 1
        end = time.monotonic() + (5 if self.before else 0)          # on a reload the bus may still be clearing up after us
        while not ask():
            if time.monotonic() > end: sys.exit("cheetah-session: a session is already running here")
            time.sleep(.05)
        self.serve()
        if self.before: self.take_over()
        else: carry.clear()
        self.resources(); self.idle = Idle()
        try:
            from . import displays
            if not self.before: displays.restore()
        except Exception as e: log("displays:", e)
        try:
            from . import iconthemes
            iconthemes.refresh()                                   # before any program looks for its icons
        except Exception as e: log("icon themes:", e)
        try: Gio.Subprocess.new(["cheetah-grab", "--tidy-folder"], Gio.SubprocessFlags.NONE)   # screenshots is now Screenshots
        except GLib.Error as e: log("cheetah-grab:", e.message)
        self.wm = Part(self, "cheetah-wm", ["cheetah-wm"], ["cheetah-wm", "--no-effects"])
        self.shell, self.finder = Part(self, "cheetah-shell", ["cheetah-shell"]), Part(self, "cheetah-finder", ["cheetah-finder", "--desktop"])
        self.parts = [self.wm, self.shell, self.finder]
        self.last = {} if self.before else self.remembered()
        self.wm.start(); self.when(self.wm_up, lambda: (self.shell.start(), self.finder.start(), self.when(self.shell_up, self.settled, 8)), 6)
        for s in (signal.SIGTERM, signal.SIGHUP, signal.SIGINT): GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, s, self.leave)
        self.conf.watch(self.changed); self.power(); self.logind()
        GLib.timeout_add_seconds(5, self.tick)
        self.loop.run()
        self.finish()
        if self.again: self.start_over()

    @staticmethod
    def when(test, then, limit):
        """Run then() once test() holds, or after limit seconds in any case."""
        end = time.monotonic() + limit

        def look():
            if test() or time.monotonic() > end: then(); return False
            return True
        GLib.timeout_add(40, look)

    def wm_up(self):
        """The window named there must exist: a window manager that is gone can leave its note behind."""
        w = self.x11.get(self.x11.root, "_NET_SUPPORTING_WM_CHECK")
        return bool(w) and self.x11.get(w[0], "_NET_SUPPORTING_WM_CHECK") == w

    def shell_up(self): return self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner", V("(s)", ("org.cheetah.Shell",)), None, 0, 1000, None).unpack()[0]

    def gave_up(self, part):
        if part is self.wm: log("without a window manager the session cannot go on"); self.loop.quit()

    def settled(self):
        """The desktop is there. After a reload the programs are still running, so nothing else is started."""
        if not self.before: self.welcome(); self.autostart(); self.reopen(); return
        old = self.before.get("version")
        if old == VERSION: self.notify("The desktop was reloaded", "Your programs were left running.", True)
        else:
            self.notify("Cheetah %s is running" % VERSION, "Programs that were open already keep the version they had until you open them again.")
            self.welcome()
        GLib.timeout_add_seconds(carry.FRESH, lambda: carry.clear() and False)

    def welcome(self):
        if not self.conf.get("welcome", "startup"): return
        try: self.greeter = Gio.Subprocess.new(["cheetah-welcome"], Gio.SubprocessFlags.NONE)
        except GLib.Error as e: log("cheetah-welcome:", e.message)

    def autostart(self):
        if not self.conf.get("session", "autostart"): return
        from .autostart import entries
        ctx = Gio.AppLaunchContext(); ctx.connect("launched", lambda c, a, d: "pid" in d.unpack() and self.children.append(d.unpack()["pid"]))

        def go(e):
            try: Gio.DesktopAppInfo.new_from_filename(e.path).launch([], ctx)
            except (GLib.Error, TypeError) as x: log("autostart", e.path + ":", getattr(x, "message", "not a program that is installed here"))
            return False
        for e in entries():
            if e.on: GLib.timeout_add(e.delay * 1000 + 10, go, e)

    # --- what was open at logout
    def remembered(self):
        """Read what was open. The Finder finds its own part where it looks after a reload, so this is before it starts."""
        d = reopen.take()
        if not self.conf.get("session", "reopen"): return {}
        if d.get("finder"): carry.put("finder", d["finder"])
        return d

    def reopen(self):
        rows = self.last.get("windows") or []
        if not rows: return
        from .autostart import entries
        skip = {e.id for e in entries() if e.on} if self.conf.get("session", "autostart") else set()
        ctx = Gio.AppLaunchContext(); ctx.connect("launched", lambda c, a, d: "pid" in d.unpack() and self.children.append(d.unpack()["pid"]))
        launched = set()
        for app, files in reopen.starts(rows, skip):
            try: Gio.DesktopAppInfo.new(app).launch_uris([Gio.File.new_for_path(f).get_uri() for f in files], ctx); launched.add(app)
            except (GLib.Error, TypeError) as x: log("reopening", app + ":", getattr(x, "message", "not a program that is installed here"))
        reopen.put_back(self.x11, reopen.Programs(), rows, launched)

    def remember(self):
        """Before the windows are asked to close."""
        if not self.conf.get("session", "reopen"): reopen.forget(); return
        finder = None
        try:
            busy = self.bus.call_sync("org.cheetah.Finder", "/org/cheetah/Finder", "org.cheetah.Part", "Keep", None, None, Gio.DBusCallFlags.NO_AUTO_START, 3000, None).unpack()[0]
            if not busy: finder = carry.take("finder")
        except GLib.Error as e: log("the Finder windows are not remembered:", e.message)
        try: reopen.save(dict(finder=finder, windows=reopen.windows(self.x11, reopen.Programs(), self.windows()[0])))
        except OSError as e: log("reopening:", e)

    def resources(self):
        """For old X programs, which read the resource database."""
        g = lambda k: self.conf.get("appearance", k)
        text = "Xft.dpi: %d\nXft.antialias: %d\nXft.hinting: 1\nXft.hintstyle: %s\nXft.rgba: %s\nXcursor.theme: %s\nXcursor.size: %d\n*faceName: DejaVu Sans Mono\n" % (g("dpi"), g("antialias"), g("hint_style"), g("rgba"), g("cursor_theme"), g("cursor_size"))
        if text != getattr(self, "was", None) and shutil.which("xrdb"):
            self.was = text; subprocess.run(["xrdb", "-merge"], input=text.encode(), stderr=subprocess.DEVNULL)

    def changed(self): self.resources(); self.power(); self.lid(); self.portal.changed()

    # --- the bus
    def serve(self):
        reg = lambda path, xml, fn, prop=None: self.bus.register_object(path, Gio.DBusNodeInfo.new_for_xml(xml).interfaces[0], fn, prop, None)
        reg("/org/cheetah/Session", SESSION, self.on_session, lambda *a: V("b", self.locked))
        for p in ("/org/freedesktop/ScreenSaver", "/ScreenSaver"): reg(p, SAVER, self.on_saver)
        reg("/org/gnome/SessionManager", MANAGER, self.on_manager, lambda c, s, p, i, n: V("b", True) if n == "SessionIsActive" else V("s", "cheetah"))
        from .portal import Settings
        self.portal = Settings(self.bus, self.conf)
        for n in ("org.freedesktop.ScreenSaver", "org.gnome.SessionManager"): Gio.bus_own_name_on_connection(self.bus, n, Gio.BusNameOwnerFlags.NONE, None, None)

    def on_session(self, c, sender, path, iface, m, args, inv):
        if m == "Lock": self.lock(); inv.return_value(None)
        elif m == "Reload": self.reload(inv)
        else: self.end(args.unpack()[0], inv)

    def on_saver(self, c, sender, path, iface, m, args, inv):
        a = args.unpack(); r = None
        if m == "Lock": self.lock()
        elif m == "SimulateUserActivity": self.idle.touched = time.monotonic()
        elif m == "GetActive": r = V("(b)", (self.locker is not None,))
        elif m == "GetActiveTime": r = V("(u)", (int(time.monotonic() - self.saver_since) if self.locker else 0,))
        elif m == "GetSessionIdleTime": r = V("(u)", (int(self.idle.seconds() * 1000),))
        elif m == "SetActive":
            if a[0] and not self.locker: self.save_screen()
            r = V("(b)", (a[0],))
        elif m == "Inhibit": r = V("(u)", (self.inhibit(sender, *a, 8),))
        elif m == "UnInhibit": self.uninhibit(a[0])
        inv.return_value(r)

    def on_manager(self, c, sender, path, iface, m, args, inv):
        a = args.unpack(); r = None
        if m == "Inhibit": r = V("(u)", (self.inhibit(sender, a[0], a[2], a[3]),))
        elif m == "Uninhibit": self.uninhibit(a[0])
        elif m == "IsInhibited": r = V("(b)", (any(f & a[0] for *_, f in self.inhibitors.values()),))
        elif m == "RegisterClient":
            self.clients += 1; r = V("(o)", (self.client(self.clients),))
        inv.return_value(r)

    def client(self, n):
        p = "/org/gnome/SessionManager/Client%d" % n
        self.bus.register_object(p, Gio.DBusNodeInfo.new_for_xml(CLIENT).interfaces[0], lambda *x: x[-1].return_value(None), None, None)
        return p

    def inhibit(self, sender, app, reason, flags):
        """flags as GNOME has them: 1 logging out, 4 sleeping, 8 idleness."""
        self.cookie += 1; self.inhibitors[self.cookie] = sender, app, reason, flags; self.watch(sender)
        self.power()
        return self.cookie

    def watch(self, sender):
        if sender not in self.watches: self.watches[sender] = Gio.bus_watch_name_on_connection(self.bus, sender, Gio.BusNameWatcherFlags.NONE, None, lambda c, n: self.gone(n))

    def uninhibit(self, cookie): self.inhibitors.pop(cookie, None); self.idle.touched = time.monotonic(); self.power()

    def gone(self, name):
        for k in [k for k, v in self.inhibitors.items() if v[0] == name]: self.uninhibit(k)
        w = self.watches.pop(name, None); w and Gio.bus_unwatch_name(w)

    def kept_awake(self, flag=8): return any(f & flag for *_, f in self.inhibitors.values())

    # --- idleness and power
    def power(self):
        """The X server switches the display off by itself; the rest is ours."""
        mins = 0 if self.kept_awake() else self.conf.get("power", "blank"); s = mins * 60
        if (s,) == self.held or not shutil.which("xset"): return
        self.held = (s,)
        subprocess.run(["xset", "s", "off", "s", "noblank"] + (["dpms", str(s), str(s), str(s)] if s else ["-dpms"]), stderr=subprocess.DEVNULL)

    def tick(self):
        idle = self.idle.seconds(); awake = self.kept_awake(); g = self.conf.get
        if g("screensaver", "enabled") and not self.locker and not awake and idle >= g("screensaver", "minutes") * 60: self.save_screen()
        bat = self.on_battery(); mins = g("power", "sleep_battery" if bat else "sleep_ac")
        if mins and not awake and not self.kept_awake(4) and idle >= mins * 60 and not self.asleep: self.idle.touched = time.monotonic(); self.sleep()
        return not self.ending

    @staticmethod
    def on_battery():
        base = "/sys/class/power_supply"; seen = False
        for n in os.listdir(base) if os.path.isdir(base) else ():
            try:
                with open("%s/%s/type" % (base, n)) as f: kind = f.read().strip()
                if kind == "Mains":
                    with open("%s/%s/online" % (base, n)) as f:
                        if f.read().strip() == "1": return False
                    seen = True
                elif kind == "Battery" and n.startswith("BAT"):
                    with open("%s/%s/status" % (base, n)) as f:
                        if f.read().strip() == "Discharging": return True
            except OSError: pass
        return False

    # --- locking
    def save_screen(self): self.cover(["cheetah-lock", "--saver"] + ([] if self.conf.get("screensaver", "lock") else ["--no-lock"]), self.conf.get("screensaver", "lock"))

    def lock(self, then=None):
        if then: self.ready.append(then)
        if self.locker and self.locked: self.run_ready(); return
        if self.locker: old, self.locker = self.locker, None; old.send_signal(signal.SIGTERM)           # a saver without a lock gives way
        self.cover(["cheetah-lock"], True)

    def run_ready(self):
        fs, self.ready = self.ready, []
        for f in fs: f()

    def cover(self, argv, locks):
        try: p = Gio.Subprocess.new(argv, Gio.SubprocessFlags.STDOUT_PIPE)
        except GLib.Error as e: log("cheetah-lock:", e.message); self.run_ready(); return
        self.locker, self.saver_since = p, time.monotonic()
        out = Gio.DataInputStream.new(p.get_stdout_pipe())

        def up(st, r):
            try: l = st.read_line_finish_utf8(r)[0]
            except GLib.Error: l = None
            if l != "ready" or self.locker is not p: return
            self.locked = locks; self.tell(True); self.hint(locks); self.run_ready()

        def done(q, r):
            if self.locker is not p: return
            self.locker = None; code = p.get_exit_status() if p.get_if_exited() else -1
            self.idle.touched = time.monotonic()
            if locks and code not in (0, 1, 3, 4):              # it crashed: the screen must not stay open
                log("the lock screen stopped unexpectedly; locking again"); self.cover(["cheetah-lock"], True); return
            was, self.locked = self.locked, False; self.hint(False); self.tell(False); self.run_ready()
            if code in (3, 4): self.notify("The screen was not locked", "Another program was holding the keyboard or mouse." if code == 4 else "Passwords cannot be checked on this computer.")
        out.read_line_async(0, None, up); p.wait_async(None, done)

    def unlock(self): self.locker and self.locker.send_signal(signal.SIGUSR1)

    def tell(self, on):
        for p in ("/org/freedesktop/ScreenSaver", "/ScreenSaver"): self.bus.emit_signal(None, p, "org.freedesktop.ScreenSaver", "ActiveChanged", V("(b)", (on,)))

    def notify(self, title, text, passing=False):
        self.bus.call("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify", V("(susssasa{sv}i)", ("Cheetah", 0, "cheetah", title, text, [], {"transient": V("b", True)} if passing else {}, 8000)), None, 0, 2000, None, None)

    # --- logind
    def logind(self):
        try: self.sys = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
        except GLib.Error: self.sys = None; return
        try: self.path = self.sys.call_sync(*LOGIN, "GetSession", V("(s)", (os.environ.get("XDG_SESSION_ID") or "auto",)), None, 0, 3000, None).unpack()[0]
        except GLib.Error: self.path = None
        if DRY: return
        sub = lambda iface, sig, path, fn: self.sys.signal_subscribe(LOGIN[0] if "login1" in iface else "org.freedesktop.UPower", "org.freedesktop.DBus.Properties" if sig == "PropertiesChanged" else iface, sig, path, None, 0, fn)
        sub(LOGIN[2], "PrepareForSleep", LOGIN[1], lambda c, s, p, i, n, a: self.sleeping(a.unpack()[0]))
        if self.path:
            sub("org.freedesktop.login1.Session", "Lock", self.path, lambda *a: self.lock()); sub("org.freedesktop.login1.Session", "Unlock", self.path, lambda *a: self.unlock())
        sub("org.freedesktop.UPower", "PropertiesChanged", "/org/freedesktop/UPower", lambda c, s, p, i, n, a: "LidIsClosed" in a.unpack()[1] and self.lid_moved(a.unpack()[1]["LidIsClosed"]))
        self.take_guard(); self.lid(); self.button()

    def inhibitor(self, what, why, mode):
        try: r, fds = self.sys.call_with_unix_fd_list_sync(*LOGIN, "Inhibit", V("(ssss)", (what, "Cheetah", why, mode)), None, 0, 3000, None, None); return fds.get(r.unpack()[0])
        except GLib.Error as e: log("inhibit", what + ":", e.message); return None

    def take_guard(self):
        """Holds sleep up for the moment it takes to lock."""
        if self.guard is None and self.sys and not DRY: self.guard = self.inhibitor("sleep", "Locking the screen", "delay")

    def let_go(self):
        if self.guard is not None: os.close(self.guard); self.guard = None

    def sleeping(self, going):
        self.asleep = going
        if going: self.lock(self.let_go) if self.conf.get("power", "lock_on_sleep") else self.let_go()
        else: self.idle.touched = time.monotonic(); self.take_guard()

    def lid(self):
        """logind sleeps when the lid closes. For anything else we take that over."""
        if DRY or not self.sys: return
        mine = self.conf.get("power", "lid") != "suspend"
        if mine and self.lid_guard is None: self.lid_guard = self.inhibitor("handle-lid-switch", "The lid is set up in System Preferences", "block")
        elif not mine and self.lid_guard is not None: os.close(self.lid_guard); self.lid_guard = None

    def button(self):
        """logind would shut down at once. The window manager passes the key on to the shell, which asks first.
        The sleep key goes the same way, or the computer would be sent to sleep twice."""
        if not DRY and self.sys and self.button_guard is None: self.button_guard = self.inhibitor("handle-power-key:handle-suspend-key", "Cheetah asks what to do", "block")

    def lid_moved(self, closed):
        if closed and not self.lid_closed and self.conf.get("power", "lid") == "lock": self.lock()
        self.lid_closed = closed

    def hint(self, on):
        if self.sys and self.path and not DRY: self.sys.call(LOGIN[0], self.path, "org.freedesktop.login1.Session", "SetLockedHint", V("(b)", (on,)), None, 0, 2000, None, None)

    def sleep(self, inv=None): self.machine("Suspend", inv)

    def machine(self, verb, inv=None, done=None):
        """Suspend, Reboot or PowerOff, with polkit asking where it must."""
        if DRY or not self.sys: log("would ask the login manager to", verb); done and done(); inv and inv.return_value(None); return

        def answer(c, r):
            try: c.call_finish(r)
            except GLib.Error as e:
                log(verb + ":", e.message); self.ending = False
                inv and inv.return_dbus_error("org.cheetah.Session.Failed", Gio.DBusError.get_remote_error(e) and e.message.split(": ", 1)[-1] or e.message); return
            done and done(); inv and inv.return_value(None)
        self.sys.call(*LOGIN, verb, V("(b)", (True,)), None, 0, 55000, None, answer)

    # --- ending
    def windows(self):
        """Ordinary windows of programs, not the desktop's own, and which of them are dialogs of others."""
        x, main, dialogs = self.x11, [], {}
        own = {x.atom("_NET_WM_WINDOW_TYPE_DOCK"), x.atom("_NET_WM_WINDOW_TYPE_DESKTOP")}
        for w in x.get(x.root, "_NET_CLIENT_LIST") or []:
            if own & set(x.get(w, "_NET_WM_WINDOW_TYPE") or []): continue
            t = x.get(w, "WM_TRANSIENT_FOR")
            if t and t[0] not in (0, x.root): dialogs[w] = t[0]
            else: main.append(w)
        return main, dialogs

    def end(self, mode, inv):
        if mode == "sleep": self.sleep(inv); return
        if mode not in ("logout", "restart", "shutdown"): inv.return_dbus_error("org.cheetah.Session.Unknown", "Unknown request “%s”" % mode); return
        if self.ending: inv.return_value(None); return
        block = next((v for v in self.inhibitors.values() if v[3] & 1), None)
        if block: inv.return_dbus_error("org.cheetah.Session.Blocked", "%s is busy: %s" % (block[1] or "A program", block[2])); return
        self.ending = True; asked, questions, quiet = set(), set(), time.monotonic()
        self.remember()

        def cancel(why):
            self.ending = False; GLib.timeout_add_seconds(5, self.tick); reopen.forget()
            inv.return_dbus_error("org.cheetah.Session.Cancelled", why); return False

        def ask():
            """Every program may still save its work. While it has a question open, wait for the answer."""
            nonlocal quiet
            main, dialogs = self.windows()
            for w in main:
                if w not in asked: asked.add(w); quiet = time.monotonic(); self.x11.message(w, "_NET_CLOSE_WINDOW", 0, 2)
            if not main and not dialogs: go(); return False
            if dialogs: questions.update(dialogs.values()); quiet = time.monotonic(); return True
            still = time.monotonic() - quiet
            if still > 1.5 and questions & set(main): return cancel("")           # answered with Cancel
            if still > 20: return cancel("“%s” is still open. Save or close its windows and try again." % (self.x11.text(main[0], "_NET_WM_NAME") or "A program"))
            return True

        def go():
            if mode == "logout": inv.return_value(None); GLib.timeout_add(100, self.leave)
            else: self.machine({"restart": "Reboot", "shutdown": "PowerOff"}[mode], inv, lambda: GLib.timeout_add(300, self.loop.quit))
        if ask(): GLib.timeout_add(150, ask)

    def leave(self): self.again = False; self.loop.quit(); return False

    # --- reloading: the same login and the same programs, with a new desktop around them
    def reload(self, inv):
        """Start every part of the desktop again, this one too, from the files as they are now."""
        fail = lambda why, kind="Blocked": inv.return_dbus_error("org.cheetah.Session." + kind, why)
        locked = "The screen is locked. Unlock it and try again."
        if self.locker: fail(locked); return
        if self.ending or self.again: inv.return_value(None); return
        self.again = True                                         # from here on a second request is ignored

        def stay(why, kind="Blocked"): self.again = False; log("not reloading:", why); fail(why, kind)

        def checked(said):
            """If what is installed now works: do the parts have a moment? If not, the shell explains it."""
            if said: stay(said, "Broken"); return
            ask("org.cheetah.Finder", "/org/cheetah/Finder", lambda: ask("org.cheetah.Shell", "/org/cheetah/Shell", go))

        def ask(name, path, then):
            def got(c, r):
                try: busy = c.call_finish(r).unpack()[0]
                except GLib.Error as e: log(name, "keeps nothing for the reload:", e.message); busy = ""
                if busy: stay(busy)
                else: then()
            self.bus.call(name, path, "org.cheetah.Part", "Keep", None, None, Gio.DBusCallFlags.NO_AUTO_START, 5000, None, got)

        def go():
            if not self.again or self.ending: fail("You are logging out already."); return
            if self.locker: stay(locked); return
            inv.return_value(None); GLib.timeout_add(100, lambda: self.loop.quit() and False)
        self.check([["cheetah-session", "--check"], ["cheetah-wm", "--version"]], checked)

    def check(self, todo, then):
        """Run the commands one after the other. then() gets "", or all that the one that failed said."""
        if not todo: then(""); return
        try: p = Gio.Subprocess.new(todo[0], Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE)
        except GLib.Error as e: then("Missing: %s (%s)" % (todo[0][0], e.message)); return
        timer, late = 0, []
        timer = GLib.timeout_add_seconds(30, lambda: (late.append(1), p.force_exit()) and False)

        def done(p, r):
            try: said = p.communicate_utf8_finish(r)[1]
            except GLib.Error as e: said = e.message
            if not late: GLib.source_remove(timer)
            if late: then("%s\nNo answer: %s did not finish within 30 seconds." % (said or "", todo[0][0]))
            elif p.get_if_exited() and p.get_exit_status() == 0: self.check(todo[1:], then)
            else: then((said or "").strip()[-4000:] or "%s stopped without saying why." % todo[0][0])
        p.communicate_utf8_async(None, None, done)

    def start_over(self):
        """Become the new session, in the same process, so that the login manager sees nothing of it."""
        os.environ["CHEETAH_RELOAD"] = json.dumps(dict(version=VERSION, cookie=self.cookie, clients=self.clients, children=self.children, inhibitors=self.inhibitors))
        try: self.bus.flush_sync(None)
        except GLib.Error: pass
        for argv in (["cheetah-session"], [sys.executable, "-P", "-m", "cheetah.session"]):
            try: os.execvp(argv[0], argv + sys.argv[1:])
            except OSError as e: log("reloading:", e)

    def take_over(self):
        b = self.before
        self.cookie, self.children = b.get("cookie", self.cookie), list(b.get("children", ()))
        for n in range(1, b.get("clients", 0) + 1): self.client(n)
        self.clients = b.get("clients", 0)
        for k, v in b.get("inhibitors", {}).items(): self.inhibitors[int(k)] = tuple(v); self.watch(v[0])

    def finish(self):
        self.ending = True
        if self.locker: l, self.locker = self.locker, None; l.send_signal(signal.SIGUSR1)
        for pid in () if self.again else self.children:
            try: os.kill(pid, signal.SIGTERM)
            except OSError: pass
        if self.greeter: self.greeter.send_signal(signal.SIGTERM)
        for p in reversed(self.parts): p.stop()
        end = time.monotonic() + 3; ctx = GLib.MainContext.default()
        while any(p.proc for p in self.parts) and time.monotonic() < end:
            ctx.iteration(False); time.sleep(.02)
        for p in self.parts: p.proc and p.proc.force_exit()


def check():
    """Can the desktop that is installed start? Asked before the one that is running is given up."""
    from .shell import dialogs, dock, launchpad, main, menubar, notify     # noqa: F401
    parts = {"cheetah-shell": "the menu bar and Dock", "cheetah-finder": "the Finder", "cheetah-wm": "the window manager", "cheetah-lock": "the lock screen"}
    lost = ["%s (%s)" % (parts[n], n) for n in parts if not shutil.which(n)]
    if shutil.which("ldd"):                                                # a library that a program needs may be gone
        for n in parts:
            if n == "cheetah-shell" or not shutil.which(n): continue
            r = subprocess.run(["ldd", shutil.which(n)], capture_output=True, text=True, env={**os.environ, "LC_ALL": "C"})
            lost += ["%s, for %s" % (l.split()[0], n) for l in r.stdout.splitlines() if "not found" in l]
    if not any(os.path.isdir(os.path.join(d, "themes", "Cheetah")) for d in data_dirs()): lost.append("the look of windows (themes/Cheetah)")
    if lost: sys.exit("Missing: " + ", ".join(lost))


def main():
    if "--version" in sys.argv: print("Cheetah", VERSION); return
    if "--check" in sys.argv: check(); return
    try: before = json.loads(os.environ.pop("CHEETAH_RELOAD", "null"))
    except ValueError: before = {}
    if not os.environ.get("DISPLAY"): sys.exit("cheetah-session: no display. Choose Cheetah on the login screen, or run it with startx.")
    os.chdir(os.path.expanduser("~"))
    environment()
    Session(before).run()


if __name__ == "__main__": main()
