"""Launcher, Force Quit, and the shut down / log out alerts."""
import os
import shlex
import shutil

from ..ui import Gdk, Gio, GLib, Gtk, Pango, alert, button, hbox, label, scrolled, spawn, vbox, x11
from .. import appdb


class Launcher(Gtk.Window):
    """Type a few letters of a program, or a whole command, and press Return."""
    def __init__(self, shell):
        super().__init__(title="Open", type_hint=Gdk.WindowTypeHint.DIALOG)
        self.shell = shell
        self.set_default_size(420, 330)
        self.set_position(Gtk.WindowPosition.CENTER)
        self.set_skip_taskbar_hint(True)
        self.entry = Gtk.SearchEntry(placeholder_text="Program, command or folder")
        self.store = Gtk.ListStore(Gio.Icon, str, str, str)          # icon, name, note, app id
        self.tree = Gtk.TreeView(model=self.store, headers_visible=False, enable_search=False)
        c = Gtk.TreeViewColumn()
        i = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR); c.pack_start(i, False); c.add_attribute(i, "gicon", 0)
        t = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(t, True); c.add_attribute(t, "text", 1)
        n = Gtk.CellRendererText(foreground="#8a8a8a", xalign=1); c.pack_end(n, False); c.add_attribute(n, "text", 2)
        self.tree.append_column(c)
        self.tree.connect("row-activated", lambda *a: self.go())
        self.add(vbox(self.entry, (scrolled(self.tree, h=Gtk.PolicyType.NEVER, frame=True),), hbox(None, button("Cancel", self.hide), button("Open", self.go, default=True)), spacing=10, margin=14))
        self.entry.connect("changed", lambda e: self.fill())
        self.entry.connect("activate", lambda e: self.go())
        self.connect("key-press-event", self.key)
        self.connect("delete-event", lambda *a: self.hide_on_delete())
        self.connect("focus-out-event", lambda *a: GLib.timeout_add(120, lambda: self.hide() and False if not self.is_active() else False))

    def open(self):
        if self.is_active(): self.hide(); return
        self.entry.set_text("")
        self.fill()
        self.show_all()
        self.present_with_time(Gtk.get_current_event_time() or x11_time())
        self.entry.grab_focus()

    def fill(self):
        t = self.entry.get_text().strip()
        self.store.clear()
        for a in (appdb.db().search(t)[:40] if t else appdb.recent() + [a for a in appdb.db().visible() if a not in appdb.recent()]):
            self.store.append((a.get_icon() or Gio.ThemedIcon.new("application-x-executable"), a.get_name(), "", a.get_id()))
        if t:
            p = os.path.expanduser(t)
            if os.path.exists(p) and ("/" in t): self.store.insert(0, (Gio.ThemedIcon.new("folder" if os.path.isdir(p) else "text-x-generic"), p, "open", "path:" + p))
            elif "://" in t: self.store.insert(0, (Gio.ThemedIcon.new("web-browser"), t, "open address", "uri:" + t))
            elif shutil.which((t.split() or [""])[0]): self.store.append((Gio.ThemedIcon.new("utilities-terminal"), t, "run command", "cmd:" + t))
        if len(self.store): self.tree.get_selection().select_path(0); self.tree.scroll_to_cell(0)

    def key(self, w, e):
        if e.keyval == Gdk.KEY_Escape: self.hide(); return True
        if e.keyval in (Gdk.KEY_Down, Gdk.KEY_Up) and self.entry.has_focus():
            m, it = self.tree.get_selection().get_selected()
            if it:
                n = m.get_path(it).get_indices()[0] + (1 if e.keyval == Gdk.KEY_Down else -1)
                if 0 <= n < len(self.store): self.tree.get_selection().select_path(n); self.tree.scroll_to_cell(n)
            return True

    def go(self):
        m, it = self.tree.get_selection().get_selected()
        if not it: self.get_display().beep(); return
        ident = m[it][3]
        self.hide()
        if ident.startswith("path:"): self.shell.open_uri(Gio.File.new_for_path(ident[5:]).get_uri())
        elif ident.startswith("uri:"): self.shell.open_uri(ident[4:])
        elif ident.startswith("cmd:"):
            try: spawn(*shlex.split(ident[4:]))
            except ValueError: self.get_display().beep()
        else:
            a = appdb.db().get(ident)
            if a: appdb.launch(a); self.shell.dock.launching[ident] = True; self.shell.dock.start_bounce(ident)


def x11_time():
    w = Gdk.get_default_root_window()
    from gi.repository import GdkX11
    return GdkX11.x11_get_server_time(w) if w.get_events() & Gdk.EventMask.PROPERTY_CHANGE_MASK else Gdk.CURRENT_TIME


class ForceQuit(Gtk.Window):
    def __init__(self, shell):
        super().__init__(title="Force Quit Applications", resizable=False)
        self.shell = shell
        self.set_position(Gtk.WindowPosition.CENTER)
        self.set_keep_above(True)
        self.set_icon_name("cheetah-force-quit")
        self.store = Gtk.ListStore(Gio.Icon, str, str)
        self.tree = Gtk.TreeView(model=self.store, headers_visible=False)
        c = Gtk.TreeViewColumn()
        i = Gtk.CellRendererPixbuf(); c.pack_start(i, False); c.add_attribute(i, "gicon", 0)
        t = Gtk.CellRendererText(); c.pack_start(t, True); c.add_attribute(t, "text", 1)
        self.tree.append_column(c)
        s = scrolled(self.tree, frame=True); s.set_size_request(300, 170)
        self.quit = button("Force Quit", self.go, default=True)
        self.add(vbox(label("If a program does not respond for a while, select its name and click Force Quit.", "aqua-small", wrap=True, max_width_chars=44), s,
                      hbox(label("You can open this window by pressing\nSuper-Alt-Escape.", "aqua-small", "dim-label"), None, self.quit), spacing=10, margin=16))
        self.connect("delete-event", lambda *a: self.hide_on_delete())
        self.connect("key-press-event", lambda w, e: self.hide() if e.keyval == Gdk.KEY_Escape else None)
        for sig in ("window-opened", "window-closed"): shell.screen.connect(sig, lambda *a: self.fill() if self.get_visible() else None)
        self.fill()

    def open(self): self.fill(); self.show_all(); self.present()

    def fill(self):
        self.store.clear()
        seen = set()
        for w in self.shell.windows():
            k = self.shell.key_of(w)
            if k in seen or w.get_pid() == os.getpid(): continue
            seen.add(k)
            a = appdb.db().get(k)
            self.store.append((a.get_icon() if a and a.get_icon() else Gio.ThemedIcon.new("application-x-executable"), self.shell.app_name(w), k))
        self.store.append((Gio.ThemedIcon.new("cheetah-finder"), "Finder", "finder"))
        self.quit.set_sensitive(True)
        self.tree.get_selection().select_path(0)

    def go(self):
        m, it = self.tree.get_selection().get_selected()
        if not it: return
        name, key = m[it][1], m[it][2]

        def done(b):
            if b != "Force Quit": return
            if key == "finder" or "Finder" in key: self.shell.restart_finder(); return
            pids = {w.get_pid() for w in self.shell.windows() if self.shell.key_of(w) == key}
            xids = [w.get_xid() for w in self.shell.windows() if self.shell.key_of(w) == key]
            for p in pids:
                if p > 1 and p != os.getpid():
                    try: os.kill(p, 9)
                    except OSError: pass
            if not any(p > 1 for p in pids):
                for x in xids: x11.kill(x)
        alert(self, "Do you want to force “%s” to quit?" % name, "You will lose any unsaved changes.", ("Cancel", "Force Quit"), done)


_power = [None]


def power(shell, mode):
    """mode: shutdown | restart | sleep | logout"""
    if _power[0]: _power[0].present(); return
    if mode == "sleep": shell.end("sleep"); return
    txt, ok, icon = {"shutdown": ("Are you sure you want to shut down your computer now?", "Shut Down", "pref-energy"),
                     "restart": ("Are you sure you want to restart your computer now?", "Restart", "pref-energy"),
                     "logout": ("Are you sure you want to quit all applications and log out now?", "Log Out", "pref-login")}[mode]
    if mode == "logout" and not shell.confirm_logout(): shell.end("logout"); return
    btns = ("Restart", "Sleep", "Cancel", "Shut Down") if mode == "shutdown" else ("Cancel", ok)
    left = [120]

    def done(b):
        _power[0] = None
        GLib.source_remove(timer)
        m = {"Restart": "restart", "Sleep": "sleep", "Shut Down": "shutdown", "Log Out": "logout"}.get(b)
        if m: shell.end(m)
    note = label("", "aqua-small")
    say = lambda: note.set_text("If you do nothing, the computer will %s automatically in %d seconds." % ({"shutdown": "shut down", "restart": "restart", "logout": "log out"}[mode], left[0]))
    say()
    d = alert(None, txt, "", btns, done, icon=icon, extra=note)
    d.set_position(Gtk.WindowPosition.CENTER)
    d.set_keep_above(True)
    d.connect("key-press-event", lambda w, e: d.response(btns.index("Cancel") + 1) if e.keyval == Gdk.KEY_Escape else None)
    _power[0] = d

    def count():
        left[0] -= 1
        if left[0] <= 0: d.response(len(btns)); return False
        say()
        return True
    timer = GLib.timeout_add_seconds(1, count)
