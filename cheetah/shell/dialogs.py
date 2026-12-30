"""Launcher, Force Quit, and the shut down / log out alerts."""
import os
import shlex
import shutil

from ..ui import Gdk, Gio, GLib, Gtk, Pango, alert, button, hbox, label, scrolled, spawn, vbox, x11
from .. import appdb
from ..apps.sherlock import Search
from ..config import conf
from ..sums import work_out


class Files:
    """The files whose names fit what was typed, best first. Looks through the home folder in the background."""
    SHOWN, ENOUGH, SECONDS = 8, 300, 6

    def __init__(self, words, show):
        self.words, self.show, self.hits = words.casefold(), show, []
        q = dict(name=words, text="", where=[GLib.get_home_dir()], kind=None, days=0, size=0, hidden=False)
        self.search = Search(q, self.found, lambda s: False)
        self.timer = GLib.timeout_add_seconds(self.SECONDS, self.late)

    def late(self): self.timer = 0; self.search.stop = True; return False

    def stop(self):
        self.search.stop = True
        if self.timer: GLib.source_remove(self.timer); self.timer = 0

    def rank(self, path):
        n, depth = os.path.basename(path).casefold(), path.count("/")
        return 0 if self.words in (n, os.path.splitext(n)[0]) else 1 if n.startswith(self.words) else 2, depth, n

    def found(self, search, rows):
        if search.stop: return False
        self.hits = sorted(self.hits + [(r[0], r[2]) for r in rows], key=lambda h: self.rank(h[0]))
        if len(self.hits) >= self.ENOUGH: search.stop = True
        self.show(self.hits[:self.SHOWN])
        return False


class Launcher(Gtk.Window):
    """Type a few letters of a program or file, a sum, or a whole command, and press Return."""
    def __init__(self, shell):
        super().__init__(title="Open", type_hint=Gdk.WindowTypeHint.DIALOG)
        self.shell, self.files, self.timer = shell, None, 0
        self.set_default_size(420, 330)
        self.set_position(Gtk.WindowPosition.CENTER)
        self.set_skip_taskbar_hint(True)
        self.entry = Gtk.SearchEntry(placeholder_text="Program, file, sum or command")
        self.store = Gtk.ListStore(Gio.Icon, str, str, str)          # icon, name, note, app id
        self.tree = Gtk.TreeView(model=self.store, headers_visible=False, enable_search=False)
        c = Gtk.TreeViewColumn()
        i = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR); c.pack_start(i, False); c.add_attribute(i, "gicon", 0)
        t = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(t, True); c.add_attribute(t, "text", 1)
        n = Gtk.CellRendererText(foreground="#8a8a8a", xalign=1); c.pack_end(n, False); c.add_attribute(n, "text", 2)
        self.tree.append_column(c)
        self.tree.connect("row-activated", lambda *a: self.go())
        self.ok = button("Open", self.go, default=True); self.tree.get_selection().connect("changed", lambda *a: self.name_button())
        self.add(vbox(self.entry, (scrolled(self.tree, h=Gtk.PolicyType.NEVER, frame=True),), hbox(None, button("Cancel", self.hide), self.ok), spacing=10, margin=14))
        self.entry.connect("changed", lambda e: self.fill())
        self.entry.connect("activate", lambda e: self.go())
        self.connect("key-press-event", self.key)
        self.connect("delete-event", lambda *a: self.hide_on_delete()); self.connect("hide", lambda *a: self.halt())
        self.connect("focus-out-event", lambda *a: GLib.timeout_add(120, lambda: self.hide() and False if not self.is_active() else False))

    def open(self):
        if self.get_visible() and self.is_active(): self.hide(); return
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
            s = work_out(t)
            if s is not None: self.store.insert(0, (Gio.ThemedIcon.new("cheetah-calculator"), "= " + s, "Return copies it", "sum:" + s))
        self.first()
        self.halt()
        if len(t) > 1 and "/" not in t: self.timer = GLib.timeout_add(180, self.look, t)

    def first(self):
        if len(self.store): self.tree.get_selection().select_path(0); self.tree.scroll_to_cell(0)

    # --- files, which come a moment later and go below the rest
    def halt(self):
        if self.timer: GLib.source_remove(self.timer); self.timer = 0
        if self.files: self.files.stop(); self.files = None

    def look(self, t): self.timer = 0; self.files = Files(t, self.show_files); return False

    def show_files(self, hits):
        m, it = self.tree.get_selection().get_selected()
        was = m[it][3] if it else None; home = GLib.get_home_dir()
        for r in [r for r in self.store if r[3].startswith("file:")]: self.store.remove(r.iter)
        for p, kind in hits:
            d = os.path.dirname(p); d = "Home" if d == home else os.path.basename(d)
            self.store.append((Gio.content_type_get_icon(kind), GLib.filename_display_name(os.path.basename(p)), "in " + GLib.filename_display_name(d), "file:" + GLib.filename_to_uri(p)))
        again = next((r for r in self.store if r[3] == was), None)
        if again: self.tree.get_selection().select_iter(again.iter)
        else: self.first()

    def name_button(self):
        m, it = self.tree.get_selection().get_selected()
        self.ok.set_label("Copy" if it and m[it][3].startswith("sum:") else "Open")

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
        elif ident.startswith("file:"): self.shell.open_uri(ident[5:])
        elif ident.startswith("sum:"): Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text(ident[4:], -1)
        elif ident.startswith("cmd:"):
            try: spawn(*shlex.split(ident[4:]))
            except ValueError: self.get_display().beep()
        else:
            a = appdb.db().get(ident)
            if a: appdb.launch(a); self.shell.bounce(ident)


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


def reload_trouble(said):
    """What to tell when the installed version failed its test: said is all that the test printed."""
    last = ([l.strip() for l in said.split("\n") if l.strip()] or ["It gave no reason."])[-1]
    if last.startswith("Missing: "): why = "These parts of Cheetah are not where they should be: %s." % last[9:].rstrip(".")
    elif last.startswith("No answer: "): why = last[11:]
    elif "Traceback" in said: why = "One of Cheetah's files has an error in it: %s" % (last if len(last) < 200 else last[:200] + "…")
    else: why = last if len(last) < 200 else last[:200] + "…"
    return ("Before it reloads, Cheetah tests the version that is installed now, because one that does not work would log you out. The test failed, so nothing was changed. "
            "Your programs are still open, and you can go on working.\n\n"
            "What is wrong:\n%s\n\n"
            "What you can do:\n"
            "1. If an update is still being installed, wait until it is done and reload again.\n"
            "2. If not, install Cheetah once more with this command in Terminal, then reload:\n"
            "     %s\n"
            "3. Do not log out before a reload has worked: the desktop may not start again.") % (why,
            "sudo emerge --oneshot cheetah-desktop" if shutil.which("emerge") else "sudo apt install --reinstall cheetah-desktop")


def reload_failed(shell, said):
    def done(b):
        if b != "Copy Details": return
        from .. import VERSION
        Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text("Cheetah %s could not reload.\n%s" % (VERSION, said), -1)
    alert(None, "The desktop was not reloaded, because the installed version of Cheetah does not work.", reload_trouble(said), ("Copy Details", "OK"), done).set_position(Gtk.WindowPosition.CENTER)


def power(shell, mode, countdown=True):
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
        if timer: GLib.source_remove(timer)
        m = {"Restart": "restart", "Sleep": "sleep", "Shut Down": "shutdown", "Log Out": "logout"}.get(b)
        if m: shell.end(m)
    note = label("", "aqua-small")
    say = lambda: note.set_text("If you do nothing, the computer will %s automatically in %d seconds." % ({"shutdown": "shut down", "restart": "restart", "logout": "log out"}[mode], left[0]))
    if countdown: say()
    again = Gtk.CheckButton(label="Reopen windows when logging back in", active=conf.get("session", "reopen"))
    again.connect("toggled", lambda b: conf.set("session", "reopen", b.get_active()))
    d = alert(None, txt, "", btns, done, icon=icon, extra=vbox(note, again, spacing=6) if countdown else again)
    d.set_position(Gtk.WindowPosition.CENTER)
    d.set_keep_above(True)
    d.connect("key-press-event", lambda w, e: d.response(btns.index("Cancel") + 1) if e.keyval == Gdk.KEY_Escape else None)
    _power[0] = d

    def count():
        left[0] -= 1
        if left[0] <= 0: d.response(len(btns)); return False
        say()
        return True
    timer = GLib.timeout_add_seconds(1, count) if countdown else 0
