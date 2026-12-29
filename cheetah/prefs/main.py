"""System Preferences.

cheetah-preferences [PANE]
cheetah-preferences general --add-icon-theme    asks for the address of an icon theme"""
import time

from .. import appdb
from ..config import conf
from ..ui import HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, Pango, Window, css, label, run, vbox
from . import hardware, more, network, personal, system

GROUPS = (("Personal", (personal.DesktopPane, personal.Dock, personal.General, more.International, personal.Login, personal.MenuBar, more.Notifications, personal.ScreenSaver)),
          ("Hardware", (more.Bluetooth, hardware.Displays, hardware.Energy, hardware.Keyboard, hardware.Mouse, more.Printers, hardware.Sound)),
          ("Internet & Network", (network.Network, more.Sharing, system.Defaults)),
          ("System", (system.Accounts, system.DateTime, system.Shortcuts, system.Software, more.UniversalAccess, system.Windows)))
PANES = {c.ident: c for _, cs in GROUPS for c in cs}
ALIAS = {"wallpaper": "desktop", "background": "desktop", "appearance": "general", "power": "energy", "date": "datetime", "autostart": "login", "users": "accounts",
         "language": "international", "region": "international", "accessibility": "access", "universal-access": "access", "print": "printers", "notify": "notifications"}
KEYWORDS = {"general": "appearance accent colour blue purple pink red orange green teal graphite lines stripes pinstripes dark mode light night look color theme icons font text size smoothing scroll bar recent items",
            "desktop": "wallpaper background picture photo folder icons rotate", "dock": "magnification size position hide minimize genie close closing window animation effect fade shrink bounce every display monitor",
            "menubar": "clock time date battery volume network workspaces global menu clipboard history copy paste notifications bell every display monitor", "screensaver": "saver lock password idle hot corners",
            "login": "startup autostart login items open at login", "displays": "night light warm colours evening blue monitor screen resolution rotation brightness mirror refresh size scale scaling hidpi retina larger every display second",
            "energy": "power button sleep battery lid suspend shut down display", "keyboard": "layout repeat caps lock language input num lock",
            "mouse": "trackpad touchpad pointer speed double click scroll natural tap", "sound": "volume speaker microphone output input alert",
            "network": "wifi wireless ethernet vpn ip address proxy", "defaults": "default programs browser mail open with cheetah programs",
            "accounts": "user password picture login account", "datetime": "date time zone clock ntp", "shortcuts": "keyboard shortcuts keys commands hotkeys screenshot print screen picture grab capture folder",
            "software": "updates install upgrade packages", "windows": "focus title bar workspaces effects shadows compositing tiling snap"}
COLS = 8
CSS = """
.pref-cell { padding: 4px 2px; border-radius: 10px; }
.pref-cell.spot { background-image: radial-gradient(circle, rgba(255,255,255,.95) 30%, rgba(255,255,140,.55) 55%, rgba(255,255,255,0) 75%); }
.pref-group { background-image: linear-gradient(to bottom, rgba(0,0,0,.06), rgba(0,0,0,.02)); border-top: 1px solid rgba(0,0,0,.12); }
"""


def words(c): return (c.title + " " + c.ident + " " + getattr(c, "keywords", "") + " " + KEYWORDS.get(c.ident, "")).casefold()


class Prefs(Window):
    def __init__(self, app):
        super().__init__(app, "System Preferences", resizable=False)
        css(CSS)
        bar = self.add_toolbar()
        bar.tool("cheetah-preferences", "Show All", self.act_show_all); bar.space(False, line=True)
        self.favs = Gtk.Box(spacing=2); bar.add_widget(self.favs)
        self.favs.drag_dest_set(Gtk.DestDefaults.ALL, [Gtk.TargetEntry.new("cheetah-pane", Gtk.TargetFlags.SAME_APP, 0)], Gdk.DragAction.COPY)
        self.favs.connect("drag-data-received", self.dropped)
        self.favs.set_size_request(60, -1)
        self.find = Gtk.SearchEntry(placeholder_text="Search", width_chars=16, valign=Gtk.Align.CENTER)
        self.find.connect("search-changed", lambda e: self.search()); self.find.connect("activate", lambda e: self.search(go=True))
        self.find.set_margin_end(8)
        bar.add_widget(self.find, end=True)
        self.body = Gtk.Box(); self.body.set_size_request(640, -1); self.box.pack_start(self.body, True, True, 0)
        self.pane, self.now, self.cells, self.anim = None, None, [], 0
        self.fill_favs(); conf.watch(self.fill_favs)
        self.act_show_all(); self.box.show_all(); self.overlay.show_all(); self.show()
        self.connect("key-press-event", self.key)

    def key(self, w, e):
        if e.keyval == Gdk.KEY_Escape and self.now is not None: self.act_show_all(); return True
        if e.keyval == Gdk.KEY_f and e.state & Gdk.ModifierType.CONTROL_MASK: self.find.grab_focus(); return True
        return False

    # --- the toolbar's own panes
    def fav_ids(self): return [k for k in conf.get("preferences", "toolbar").split(";") if k in PANES]

    def fill_favs(self):
        ids = self.fav_ids()
        if getattr(self, "_favs_seen", None) == ids: return
        self._favs_seen = ids
        for c in self.favs.get_children(): self.favs.remove(c); c.destroy()
        from ..ui import big_button
        for k in ids:
            b = big_button(PANES[k].icon, PANES[k].title, lambda k=k: self.open_pane(k), 32)
            b.connect("button-press-event", lambda w, e, k=k: e.button == 3 and (self.menu(e, [("Remove from Toolbar", lambda: self.set_favs([x for x in self.fav_ids() if x != k]))]) or True))
            self.favs.pack_start(b, False, False, 0); b.show_all()

    def set_favs(self, ids): conf.set("preferences", "toolbar", ";".join(ids))

    def dropped(self, w, ctx, x, y, data, info, t):
        k = data.get_text() or ""
        if k in PANES and k not in self.fav_ids(): self.set_favs(self.fav_ids() + [k])

    def menu(self, e, items):
        m = Gtk.Menu()
        for text, fn in items:
            i = Gtk.MenuItem(label=text); i.connect("activate", lambda w, fn=fn: fn()); m.append(i)
        m.show_all(); m.attach_to_widget(self, None); m.popup_at_pointer(e)
        return True

    # --- switching panes
    def put(self, w, title):
        old = self.body.get_allocated_width(), self.body.get_allocated_height()
        for c in self.body.get_children(): self.body.remove(c); c.destroy()
        self.body.pack_start(w, True, True, 0); w.show(); self.set_title(title)
        want = max(640, w.get_preferred_width()[1]), w.get_preferred_height()[1]
        if self.anim: GLib.source_remove(self.anim); self.anim = 0
        if not self.get_mapped() or not conf.get("appearance", "animations") or old[1] <= 1:
            self.body.set_size_request(640, -1); self.resize(1, 1); return
        w.set_opacity(0); start = time.monotonic()

        def step():
            k = min(1.0, (time.monotonic() - start) / .18); e = 1 - (1 - k) ** 3
            self.body.set_size_request(int(old[0] + (want[0] - old[0]) * e), int(old[1] + (want[1] - old[1]) * e)); self.resize(1, 1)
            if k < 1: return True
            self.anim = 0; w.set_opacity(1); self.body.set_size_request(640, -1); self.resize(1, 1)
            return False
        self.anim = GLib.timeout_add(12, step)

    def act_show_all(self): self.now = None; self.put(self.grid(), "System Preferences"); self.search()

    def open_pane(self, k, again=False):
        k = ALIAS.get(k, k)
        if k not in PANES: self.act_show_all(); return
        if self.now == k and not again: return
        self.now = k; self.put(PANES[k](self), PANES[k].title)

    def add_icon_theme(self):
        """Open General with its question for an address, unless it is busy with one."""
        self.open_pane("general"); pane = self.body.get_children()[0]
        asking = any(x.get_transient_for() is self and x.get_visible() for x in Gtk.Window.list_toplevels())
        if not pane.fetching and not asking: pane.ask_theme()

    def search(self, go=False):
        t = self.find.get_text().strip().casefold()
        if t and self.now is not None: self.now = None; self.put(self.grid(), "System Preferences")
        hits = [(b, k) for b, k, text in self.cells if t and all(x in text for x in t.split())]
        for b, k, text in self.cells:
            hit = any(b is h for h, _ in hits)
            b.set_opacity(1.0 if not t or hit else .3)
            (b.get_style_context().add_class if hit else b.get_style_context().remove_class)("spot")
        if go and hits: self.find.set_text(""); hits[0][0].clicked()

    def grid(self):
        v = vbox(spacing=0, margin=0); v.set_margin_bottom(10)
        extra = [a for a in appdb.db().visible() if "Settings" in (a.get_categories() or "").split(";") and not (a.get_id() or "").startswith("org.cheetah.")]
        groups = [(t, [(c.icon, c.title, lambda k=c.ident: self.open_pane(k), c.ident, words(c)) for c in cs]) for t, cs in GROUPS]
        if extra: groups.append(("Other", [(a.get_icon() or "preferences-system", a.get_name(), lambda a=a: appdb.launch(a), None, a.get_name().casefold() + " " + " ".join(a.get_keywords() or []).casefold())
                                           for a in sorted(extra, key=lambda a: a.get_name().casefold())]))
        self.cells = []
        for n, (title, items) in enumerate(groups):
            head = Gtk.Box()
            if n: head.get_style_context().add_class("pref-group")
            l = label(title, "aqua-strong"); l.set_margin_start(16); l.set_margin_top(7); l.set_margin_bottom(2); head.pack_start(l, False, False, 0)
            v.pack_start(head, False, False, 0)
            f = Gtk.Grid(column_homogeneous=True); f.set_margin_start(8); f.set_margin_end(8); f.set_margin_bottom(4)
            for i, (icon, name, fn, k, text) in enumerate(items): f.attach(self.cell(icon, name, fn, k, text), i % COLS, i // COLS, 1, 1)
            for i in range(len(items), COLS): f.attach(Gtk.Box(), i, 0, 1, 1)
            v.pack_start(f, False, False, 0)
        if len(extra) > 8:
            s = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER); s.add(v); s.set_size_request(-1, 600); s.show_all(); return s
        v.show_all()
        return v

    def cell(self, icon, name, fn, k, text):
        b = Gtk.Button(relief=Gtk.ReliefStyle.NONE); b.get_style_context().add_class("big-tool"); b.get_style_context().add_class("pref-cell")
        im = Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.INVALID) if isinstance(icon, str) else Gtk.Image.new_from_gicon(icon, Gtk.IconSize.INVALID); im.set_pixel_size(40)
        l = Gtk.Label(label=name, justify=Gtk.Justification.CENTER, wrap=True, max_width_chars=11, lines=2, ellipsize=Pango.EllipsizeMode.END, valign=Gtk.Align.START); l.set_size_request(74, 28)
        b.add(vbox(im, l, spacing=3)); b.connect("clicked", lambda *a: fn())
        if k:
            b.drag_source_set(Gdk.ModifierType.BUTTON1_MASK, [Gtk.TargetEntry.new("cheetah-pane", Gtk.TargetFlags.SAME_APP, 0)], Gdk.DragAction.COPY)
            b.drag_source_set_icon_name(icon)
            b.connect("drag-data-get", lambda w, ctx, data, info, t, k=k: data.set_text(k, -1))
            b.connect("button-press-event", lambda w, e, k=k: e.button == 3 and self.menu(e, [("Open", lambda: self.open_pane(k)),
                      ("Remove from Toolbar", lambda: self.set_favs([x for x in self.fav_ids() if x != k])) if k in self.fav_ids() else ("Add to Toolbar", lambda: self.set_favs(self.fav_ids() + [k]))]))
        self.cells.append((b, k, text))
        return b


class Preferences(App):
    ident, name, icon, blurb = "org.cheetah.Preferences", "System Preferences", "cheetah-preferences", "Sets the computer up the way you like it."
    help_topic = "prefs"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w")]), ("Edit", [("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a"), None, ("Find", "app.find", "<Primary>f")]),
                ("View", [("Show All Preferences", "win.show-all", "<Primary>l")] + [x for _, cs in GROUPS for x in [None] + [(c.title, "app.pane::" + c.ident) for c in cs]]), WINDOW, HELP]

    states = {"pane": ""}

    def win(self): return next((w for w in self.get_windows() if isinstance(w, Prefs)), None) or Prefs(self)
    def act_pane(self, k): w = self.win(); w.present(); w.open_pane(k)
    def act_find(self): w = self.win(); w.present(); w.find.grab_focus()

    def do_command_line(self, cl):
        a = [x for x in cl.get_arguments()[1:] if not x.startswith("-")]; w = self.win()
        if a: w.open_pane(a[0])
        w.present_with_time(Gtk.get_current_event_time())
        if "--add-icon-theme" in cl.get_arguments(): w.add_icon_theme()
        return 0


def main(): run(Preferences())


if __name__ == "__main__": main()
