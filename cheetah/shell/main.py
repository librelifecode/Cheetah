"""cheetah-shell: menu bar, Dock, notifications and the desktop's housekeeping."""
import os
import signal
import subprocess
import sys
import threading

# appmenu-gtk-module, which hands programs' menus to the menu bar, would hide the
# bar's own. It reads this as GTK starts; programs opened from here must not inherit it.
_proxy = os.environ.get("UBUNTU_MENUPROXY")
os.environ["UBUNTU_MENUPROXY"] = "0"

import gi
gi.require_version("Wnck", "3.0")
from ..ui import Gdk, Gio, GLib, Gtk, alert, prepare, spawn, x11  # noqa: E402
from gi.repository import Wnck  # noqa: E402
from .. import appdb, carry, displays  # noqa: E402
from ..audio import Audio  # noqa: E402
from ..config import conf  # noqa: E402

if _proxy is None: del os.environ["UBUNTU_MENUPROXY"]
else: os.environ["UBUNTU_MENUPROXY"] = _proxy

XML = """<node><interface name="org.cheetah.Shell"><method name="Command"><arg name="command" type="s" direction="in"/></method>
<method name="Notify"><arg type="s" direction="in"/><arg type="s" direction="in"/></method></interface></node>"""
LOGIND = ("org.freedesktop.login1", "/org/freedesktop/login1/session/auto", "org.freedesktop.login1.Session")


class Shell:
    def __init__(self):
        prepare("cheetah-shell", "Cheetah", "cheetah")
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        Wnck.set_client_type(Wnck.ClientType.PAGER)
        self.screen = Wnck.Screen.get_default()
        self.screen.force_update()
        self.audio = Audio()
        from . import dialogs, dock, menubar, notify, polkit
        self.dialogs = dialogs
        self.notifier = notify.Notifier(self.bus, self.monitor)
        self.bezel = notify.Bezel(self.monitor)
        from .agenda import Agenda
        self.agenda = Agenda(self)
        self.bars, self.docks = [], []             # the main display's first; the others only while they are wanted
        self.new_bar, self.new_dock = lambda n: menubar.MenuBar(self, n), lambda n: dock.Dock(self, n)
        self.menubar = self.new_bar(0); self.bars.append(self.menubar)
        self.dock = self.new_dock(0); self.docks.append(self.dock)
        self.spread()
        conf.watch(self.spread)
        from .. import names
        if names.folder() in os.environ.get("XDG_DATA_DIRS", "").split(":"): appdb.db().listeners.insert(0, names.refresh)
        self.launcher = self.forcequit = self.pad = None
        self.warned, self.monitors = 101, None
        self.displays_changed()
        self.bus.register_object("/org/cheetah/Shell", Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], self.call, None, None)
        Gio.bus_own_name_on_connection(self.bus, "org.cheetah.Shell", 0, None, None)
        self.screen.connect("active-window-changed", lambda *a: self.refresh_menus())
        self.refresh_menus(True)
        g = Gdk.Screen.get_default()
        self._place = 0
        for s in ("monitors-changed", "size-changed"): g.connect(s, lambda *a: self.replace())
        if not os.environ.get("CHEETAH_NO_POLKIT"): self.agent = polkit.Agent()
        from .corners import Corners
        self.corners = Corners(self)
        from .clipboard import History
        self.clipboard = History(self)
        GLib.timeout_add_seconds(5, self.ready_launchpad)
        carry.listen(self.bus, "/org/cheetah/Shell", lambda: (self.clipboard.keep(), self.notifier.keep()) and "")

    # --- what is where
    def monitor(self):
        d = Gdk.Display.get_default()
        return (d.get_primary_monitor() or d.get_monitor(0)).get_geometry()

    def screens(self):
        """The displays, the main one first. Mirrored ones count once."""
        d, out = Gdk.Display.get_default(), [self.monitor()]
        for n in range(d.get_n_monitors()):
            g = d.get_monitor(n).get_geometry()
            if g.width and g.height and not any((g.x, g.y) == (o.x, o.y) for o in out): out.append(g)
        return out

    def spread(self):
        """Give every display a menu bar and a Dock, if that is wanted. Those no longer needed are kept, hidden, for the next time."""
        n = len(self.screens())
        was = [w.used for w in self.bars]
        for rows, new, group in ((self.bars, self.new_bar, "menubar"), (self.docks, self.new_dock, "dock")):
            want = n if conf.get(group, "every_display") else 1
            while len(rows) < want:
                rows.append(new(len(rows)))
                if rows is self.bars: rows[-1].refresh(True)
            for k, w in enumerate(rows): w.use(k < want)
        if [w.used for w in self.bars] != was: [k.place() for k in self.docks]       # a Dock at the side ends below the menu bar

    def has_bar(self, which): return which < len(self.bars) and self.bars[which].used
    def refresh_menus(self, force=False):
        for b in self.bars: b.refresh(force)

    def dock_for(self, w):
        """The Dock a window belongs to: the one on its display, or else the main one."""
        x, y, ww, h = w.get_geometry()
        on = [k for k in self.docks if k.used]
        return next((k for k in on if k.mon.x <= x + ww / 2 < k.mon.x + k.mon.width and k.mon.y <= y + h / 2 < k.mon.y + k.mon.height), on[0] if on else None)

    def bounce(self, key):
        """A program is starting: its icon jumps in every Dock."""
        for k in self.docks: k.launching[key] = True; k.start_bounce(key)

    def replace(self):
        if self._place: GLib.source_remove(self._place)

        def go():
            self._place = 0; self.spread()
            for w in self.bars + self.docks: w.place()
            return False
        self._place = GLib.timeout_add(150, go)

    def windows(self):
        T = Wnck.WindowType
        return [w for w in self.screen.get_windows() if w.get_window_type() not in (T.DOCK, T.DESKTOP, T.SPLASHSCREEN) and not w.is_skip_tasklist() and w.get_pid() != os.getpid()]

    def active_window(self):
        w = self.screen.get_active_window()
        while w and w.get_transient() and not x11.text(w.get_xid(), "_GTK_MENUBAR_OBJECT_PATH"): w = w.get_transient()
        return w

    def key_of(self, w):
        a = appdb.db().match(w.get_class_group_name(), w.get_class_instance_name())
        return a.get_id() if a else (w.get_class_group_name() or w.get_name() or "?")

    def app_name(self, w):
        if not w or w.get_window_type() == Wnck.WindowType.DESKTOP: return "Finder"
        a = appdb.db().get(self.key_of(w))
        return a.get_name() if a else (w.get_class_group_name() or w.get_name())

    # --- commands
    def menu_actions(self):
        t = Gtk.get_current_event_time
        act = lambda fn: (lambda: fn(self.screen.get_active_window()) if self.screen.get_active_window() else None)
        return {
            "about": lambda: spawn("cheetah-about"), "welcome": lambda: spawn("cheetah-welcome"), "preferences": lambda: self.preferences(), "setting": self.preferences,
            "launch": self.launch, "open": self.open_uri, "clear-recent": self.clear_recent,
            "dock-position": lambda p: conf.set("dock", "position", p), "force-quit": self.force_quit,
            "sleep": lambda: self.dialogs.power(self, "sleep"), "restart": lambda: self.dialogs.power(self, "restart"),
            "shutdown": lambda: self.dialogs.power(self, "shutdown"), "power-button": self.power_button, "logout": lambda: self.dialogs.power(self, "logout"), "lock": self.lock, "reload": self.reload,
            "hide": act(self.hide_app), "hide-others": act(lambda w: x11.message(w.get_xid(), "_CHEETAH_HIDE_APP", 2)), "show-all": self.show_all,
            "quit": self.quit_active, "close": act(lambda w: w.close(t())), "minimize": act(lambda w: w.minimize()),
            "zoom": act(lambda w: w.unmaximize() if w.is_maximized() else w.maximize()), "fullscreen": act(lambda w: w.set_fullscreen(not w.is_fullscreen())),
            "above": act(lambda w: w.unmake_above() if w.is_above() else w.make_above()), "sticky": act(lambda w: w.unpin() if w.is_pinned() else w.pin()),
            "new-window": act(self.new_window)}

    def call(self, con, sender, path, iface, method, args, inv):
        inv.return_value(None)
        a = args.unpack()
        if method == "Notify": self.notifier.show("Cheetah", *a, icon="cheetah")
        else: GLib.idle_add(lambda: self.command(a[0]) and False)

    def command(self, c):
        name, _, arg = c.partition(" ")
        step = {"up": 6, "down": -6}
        if name == "launchpad": self.launchpad()
        elif name == "launcher":
            if not self.launcher: self.launcher = self.dialogs.Launcher(self)
            self.launcher.open()
        elif name in ("expose", "expose-app"): x11.message(x11.root, "_CHEETAH_EXPOSE", name == "expose-app")
        elif name == "terminal": self.launch("org.cheetah.Terminal.desktop")
        elif name == "finder": self.open_folder(os.path.expanduser("~"))
        elif name in ("force-quit", "logout", "shutdown", "power-button", "restart", "sleep", "lock", "reload", "quit", "about", "welcome"): self.menu_actions()[name]()
        elif name == "preferences": self.preferences(arg or None)
        elif name == "displays-changed": self.displays_changed()
        elif name == "window-menu": self.window_menu(int(arg))
        elif name == "clipboard": self.clipboard.open()
        elif name in ("dictionary", "calendar", "characters"): spawn("cheetah-" + name, *(("--selection",) if name == "dictionary" else ()))
        elif name == "record": spawn("cheetah-grab", "--record")
        elif name.startswith("grab-"): spawn("cheetah-grab", "--" + name[5:])
        elif name in ("volume-up", "volume-down"):
            self.audio.set(self.audio.volume + step[name[7:]]); self.bezel.flash("volume", self.audio.volume)
            if conf.get("sound", "volume_feedback") and GLib.find_program_in_path("canberra-gtk-play"): spawn("canberra-gtk-play", "-i", "audio-volume-change")
        elif name == "volume-mute": self.audio.mute(); self.bezel.flash("muted" if self.audio.muted else "volume", self.audio.volume)
        elif name == "mic-mute": self.audio.mute(source=True)
        elif name.startswith("brightness-"): self.brightness(step[name[11:]])
        elif name.startswith("media-"): self.media({"play": "PlayPause", "next": "Next", "prev": "Previous", "stop": "Stop"}[name[6:]])

    def make_launchpad(self):
        if not self.pad:
            from .launchpad import Launchpad
            self.pad = Launchpad(self)
        return self.pad

    def ready_launchpad(self):
        """Soon after logging in, so that the first opening is as quick as the later ones."""
        if not self.pad: self.make_launchpad().warm_soon(0)
        return False

    def launchpad(self): self.make_launchpad().toggle()

    def launch(self, app_id):
        if app_id in ("org.cheetah.Launchpad.desktop", "org.cheetah.Launchpad"): self.launchpad(); return
        a = appdb.db().get(app_id)
        if a and appdb.launch(a):
            self.bounce(a.get_id())

    def open_uri(self, uri):
        try: Gio.AppInfo.launch_default_for_uri(uri, Gdk.Display.get_default().get_app_launch_context())
        except GLib.Error as e: alert(None, "The item could not be opened.", e.message)

    def open_folder(self, where): spawn("cheetah-finder", where)
    def reveal(self, path): spawn("cheetah-finder", "--reveal", path)
    def empty_trash(self): spawn("cheetah-finder", "--empty-trash")
    def trash(self, uris): spawn("cheetah-finder", "--trash", *uris)
    def restart_finder(self):
        for w in self.screen.get_windows():
            if w.get_window_type() == Wnck.WindowType.DESKTOP and w.get_pid() > 1:
                try: os.kill(w.get_pid(), signal.SIGTERM)             # the session starts it again
                except OSError: pass

    def preferences(self, pane=None): spawn("cheetah-preferences", *([pane] if pane else []))
    def lock(self):
        """Through the session, which knows whether the screen is locked already."""
        def done(c, r):
            try: c.call_finish(r)
            except GLib.Error: spawn("cheetah-lock")
        self.bus.call("org.cheetah.Session", "/org/cheetah/Session", "org.cheetah.Session", "Lock", None, None, 0, 3000, None, done)

    def displays_changed(self):
        """A monitor came or went. Changes made in System Preferences do not count."""
        def look():
            outs = displays.read(); k = displays.signature(outs)
            if outs and k != self.monitors:
                old, self.monitors = self.monitors, k
                if old: displays.restore(hotplug=True)
        threading.Thread(target=look, daemon=True).start()
    def menu_closed(self): return False
    def clear_recent(self): conf.set("session", "recent_apps", ""); Gtk.RecentManager.get_default().purge_items()

    def force_quit(self):
        if not self.forcequit: self.forcequit = self.dialogs.ForceQuit(self)
        self.forcequit.open()

    def hide_app(self, w): x11.message(w.get_xid(), "_CHEETAH_HIDE_APP", 1)

    def show_all(self):
        for w in self.windows():
            if x11.get(w.get_xid(), "_CHEETAH_APP_HIDDEN"): x11.message(w.get_xid(), "_CHEETAH_HIDE_APP", 0)

    def quit_active(self):
        w = self.active_window()
        if not w or w.get_window_type() == Wnck.WindowType.DESKTOP: return
        g = self.menubar.app_groups.get("app")
        if g and self.menubar.current == w.get_xid() and "quit" in g.list_actions(): g.activate_action("quit", None); return
        self.quit_app([k for k in self.windows() if self.key_of(k) == self.key_of(w)])

    def quit_app(self, ws):
        from .appmenu import gtk_menus
        for w in ws[:1]:                                    # ask politely through its own Quit first
            g = gtk_menus(self.bus, w.get_xid())[2].get("app")
            if g:
                g.list_actions()

                def try_quit(ws=ws):
                    if "quit" in g.list_actions(): g.activate_action("quit", None)
                    else: [k.close(0) for k in ws]
                    return False
                GLib.timeout_add(120, try_quit)
                return
        for w in ws: w.close(Gtk.get_current_event_time())

    def new_window(self, w):
        a = appdb.db().get(self.key_of(w))
        if a: appdb.new_window(a)

    def window_menu(self, xid):
        w = Wnck.Window.get(xid)
        if not w: return
        m = Wnck.ActionMenu.new(w)
        m.show_all()
        m.attach_to_widget(self.menubar, None)
        self._wm = m
        seat = Gdk.Display.get_default().get_default_seat()
        _, x, y = seat.get_pointer().get_position()
        r = Gdk.Rectangle(); r.x, r.y, r.width, r.height = x, y, 1, 1
        m.popup_at_rect(Gdk.get_default_root_window(), r, Gdk.Gravity.SOUTH_WEST, Gdk.Gravity.NORTH_WEST, None)

    # --- hardware
    def brightness(self, step):
        base = "/sys/class/backlight"
        try: name = sorted(os.listdir(base))[0]
        except (OSError, IndexError): return
        rd = lambda f: int(open(os.path.join(base, name, f)).read())
        top, cur = rd("max_brightness"), rd("brightness")
        v = max(top // 100 or 1, min(top, cur + top * step // 100))
        try:
            sysbus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
            sysbus.call(*LOGIND, "SetBrightness", GLib.Variant("(ssu)", ("backlight", name, v)), None, 0, -1, None, None)
        except GLib.Error: return
        self.bezel.flash("brightness", v * 100 // top)

    def media(self, verb):
        names = self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", None, None, 0, 1000, None).unpack()[0]
        players = [n for n in names if n.startswith("org.mpris.MediaPlayer2.")]

        def playing(n):
            try: return self.bus.call_sync(n, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get", GLib.Variant("(ss)", ("org.mpris.MediaPlayer2.Player", "PlaybackStatus")), None, 0, 300, None).unpack()[0] == "Playing"
            except GLib.Error: return False
        for n in sorted(players, key=lambda n: not playing(n))[:1]:                  # the one you can hear
            self.bus.call(n, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", verb, None, None, 0, 1000, None, None)

    def battery_changed(self, present, level, state):
        if not present or state != 2: self.warned = 101; return
        for limit, text in ((10, "Your battery is running low."), (4, "Your battery is almost empty. Save your work now.")):
            if level <= limit < self.warned:
                self.warned = limit
                self.notifier.show("Energy Saver", text, "%d%% remains." % level, "battery", hints={"urgency": 2 if limit < 5 else 1})

    # --- ending the session
    def power_button(self):
        what = conf.get("power", "button")
        if what == "ask": self.dialogs.power(self, "shutdown", countdown=False)       # it may have been touched by accident
        elif what in ("sleep", "shutdown"): self.end(what)

    def confirm_logout(self): return conf.get("session", "confirm_logout")

    def end(self, mode): self.ask_session("End", GLib.Variant("(s)", (mode,)), "The computer could not %s." % {"sleep": "sleep", "logout": "log out", "restart": "restart"}.get(mode, "shut down"))
    def reload(self): self.ask_session("Reload", None, "The desktop was not reloaded.")

    def ask_session(self, method, args, failed):
        def done(c, r):
            try: c.call_finish(r)
            except GLib.Error as e:
                kind = Gio.DBusError.get_remote_error(e) or ""
                if kind == "org.cheetah.Session.Broken": self.dialogs.reload_failed(self, e.message.split(": ", 1)[-1]); return
                why = e.message.split(": ", 1)[1].strip() if e.message.startswith("GDBus.Error:") and ": " in e.message else "" if e.message.startswith("GDBus.Error:") else e.message
                if why: alert(None, failed, why)
        self.bus.call("org.cheetah.Session", "/org/cheetah/Session", "org.cheetah.Session", method, args, None, 0, 2 ** 31 - 1, None, done)


def main():
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    if not Gdk.Display.get_default(): sys.exit("cheetah-shell: no display")
    s = Shell()
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, lambda: (s.audio.close(), Gtk.main_quit()) and False)
    Gtk.main()


if __name__ == "__main__": main()
