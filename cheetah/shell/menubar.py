"""The menu bar: paw menu, application menu, the front program's own menus,
and the menu extras on the right."""
import os

from ..ui import Gdk, Gio, GLib, Gtk, Pango, build_menu, dark, fill_menu, ink, rounded, x11
from .. import appdb
from ..config import conf
from . import appmenu, extras, sni

H = 22


def draw_logo(cr, widget, lit=False):
    """The mark at the left end of the bar: the icon theme's logo, white when
    the menu is open and light on the dark bar."""
    info = Gtk.IconTheme.get_default().lookup_icon_for_scale("cheetah-logo", 16, widget.get_scale_factor(), Gtk.IconLookupFlags.FORCE_SIZE)
    try: pb = info.load_icon() if info else None
    except GLib.Error: pb = None
    if not pb: return
    surface = Gdk.cairo_surface_create_from_pixbuf(pb, widget.get_scale_factor(), None)
    alpha = pb.get_pixels()[3::4] if pb.get_n_channels() == 4 else b"\xff"
    # a logo that fills its square, such as a badge, would only be a blot in one colour
    if (lit or dark()) and sum(alpha) < .72 * 255 * len(alpha):
        cr.set_source_rgb(*((1, 1, 1) if lit else ink())); cr.mask_surface(surface, 0, 2)
    else: cr.set_source_surface(surface, 0, 2); cr.paint()


class MenuBar(Gtk.Window):
    def __init__(self, shell, which=0):
        """which counts the displays, 0 being the main one. Only that one has the tray, whose icons can be in one place at a time."""
        super().__init__(title="Menu Bar", type_hint=Gdk.WindowTypeHint.DOCK, decorated=False, resizable=True)
        self.shell, self.which, self.used, self.current, self.dbm = shell, which, True, None, None
        self.set_accept_focus(False)
        self.stick()
        self.bus = shell.bus
        self.registrar = shell.menubar.registrar if which else appmenu.Registrar(self.bus, lambda: shell.refresh_menus(True))
        self.bar = Gtk.MenuBar()
        self.right = Gtk.MenuBar(pack_direction=Gtk.PackDirection.LTR)
        row = Gtk.Box()
        row.get_style_context().add_class("menubar")
        row.pack_start(self.bar, False, False, 0)
        row.pack_end(self.right, False, False, 0)
        self.xtray = None
        if not which:
            self.tray, self.xtray = sni.TrayArea(self.bus), sni.XTray()
            row.pack_end(self.tray, False, False, 0)
            row.pack_end(self.xtray, False, False, 0)
        row.set_margin_start(0)
        self.add(row)
        for m in (self.bar, self.right):
            m.set_size_request(-1, H)
            m.connect("insert", self._hang)
        self.connect_after("draw", self._corners)
        self.actions = Gio.SimpleActionGroup()
        for n, fn in shell.menu_actions().items():
            a = Gio.SimpleAction.new(n, GLib.VariantType("s") if n in ("launch", "open", "dock-position", "setting") else None)
            a.connect("activate", lambda a, p, fn=fn: fn(p.unpack()) if p is not None else fn())
            self.actions.add_action(a)
        for n, key in (("magnify", "magnify"), ("autohide", "autohide")):
            a = Gio.SimpleAction.new_stateful(n, None, GLib.Variant("b", conf.get("dock", key)))
            a.connect("activate", lambda a, p, key=key: conf.set("dock", key, not conf.get("dock", key)))
            self.actions.add_action(a)
        self.bar.insert_action_group("shell", self.actions)
        self.extras = extras.make(shell)
        for e in self.extras: self.right.append(e.item)
        self.paw_model, self.app_model, self.remote = Gio.Menu(), Gio.Menu(), Gio.Menu()
        self.build_paw()
        self.root_model = Gio.Menu()
        self._menus_seen = None
        self._retry = 0
        self.bar.bind_model(self.root_model, None, False)
        self.bar.connect("deactivate", lambda *a: GLib.idle_add(self.shell.menu_closed))
        appdb.db().listeners.append(self.build_paw)
        conf.watch(self._conf)
        self._conf()
        self.place()
        row.show_all()
        self._conf()
        self.show()
        self.place()

    # --- geometry
    def use(self, on):
        if on == self.used: return
        self.used = on
        if on: self.show(); self.place(); self.refresh(True)
        else: self.bar.cancel(); self.right.cancel(); self.hide()

    def place(self):
        rs = self.shell.screens()
        if not self.used or self.which >= len(rs): return
        m = rs[self.which]
        self.move(m.x, m.y)
        self.set_size_request(m.width, H)
        self.resize(m.width, H)
        if self.get_window():
            s = Gdk.Screen.get_default()
            x11.set_strut(self.get_window().get_xid(), s.get_width(), s.get_height(), top=m.y + H, start=m.x, end=m.x + m.width - 1)

    def _hang(self, bar, item, at):
        """Menus that hang from the bar keep a flat top; all others are round on every corner."""
        if item.get_submenu(): item.get_submenu().get_style_context().add_class("from-bar")

    def _corners(self, w, cr):
        a, r = self.get_allocated_width(), 7
        cr.set_source_rgb(0, 0, 0)
        cr.rectangle(0, 0, a, r); rounded(cr, 0, 0, a, 4 * r, r); cr.set_fill_rule(1); cr.clip()
        cr.rectangle(0, 0, a, r); cr.fill()

    def _conf(self):
        for e in self.extras:
            e.item.set_visible(e.wanted())
            if getattr(e, "area", None): e.area.queue_draw()           # dark or light ink
        if self.xtray: self.xtray.follow()
        for n, key in (("magnify", "magnify"), ("autohide", "autohide")):
            self.actions.lookup_action(n).set_state(GLib.Variant("b", conf.get("dock", key)))
        self.bar.queue_draw(); self.right.queue_draw()

    # --- menus
    def build_paw(self):
        apps = Gio.Menu()
        for name, icon, items in appdb.db().categories():
            sub = Gio.Menu()
            for a in items:
                it = Gio.MenuItem.new(a.get_name(), None)
                it.set_action_and_target_value("shell.launch", GLib.Variant("s", a.get_id()))
                if a.get_icon(): it.set_icon(a.get_icon())
                sub.append_item(it)
            apps.append_submenu(name, sub)
        self.recent_model = Gio.Menu()
        dock = build_menu([("Magnification", "shell.magnify"), ("Hide Automatically", "shell.autohide"), None, ("Position on Left", "shell.dock-position::left"),
                           ("Position on Bottom", "shell.dock-position::bottom"), ("Position on Right", "shell.dock-position::right"), None, ("Dock Preferences…", "shell.setting::dock")])
        fill_menu(self.paw_model, [
            ("About This Computer", "shell.about"), ("Welcome to Cheetah", "shell.welcome"), None, ("System Preferences…", "shell.preferences"), ("Dock", dock), None, ("Applications", apps),
            ("Recent Items", self.recent_model), None, ("Force Quit…", "shell.force-quit"), None, ("Sleep", "shell.sleep"), ("Restart…", "shell.restart"),
            ("Shut Down…", "shell.shutdown"), None, ("Lock Screen", "shell.lock"), ("Reload Desktop", "shell.reload"), ("Log Out…", "shell.logout")])
        self.build_recent()

    def build_recent(self):
        m = self.recent_model
        m.remove_all()
        sec = Gio.Menu()
        n = max(0, conf.get("appearance", "recent_items"))
        for a in appdb.recent()[:n]:
            it = Gio.MenuItem.new(a.get_name(), None)
            it.set_action_and_target_value("shell.launch", GLib.Variant("s", a.get_id()))
            if a.get_icon(): it.set_icon(a.get_icon())
            sec.append_item(it)
        docs = Gio.Menu()
        rm = Gtk.RecentManager.get_default()
        for r in sorted(rm.get_items(), key=lambda r: -r.get_modified()):
            if docs.get_n_items() >= n: break
            if not r.is_local() or not r.exists(): continue
            it = Gio.MenuItem.new(r.get_display_name().replace("_", "__"), None)
            it.set_action_and_target_value("shell.open", GLib.Variant("s", r.get_uri()))
            if r.get_gicon(): it.set_icon(r.get_gicon())
            docs.append_item(it)
        if sec.get_n_items(): m.append_section("Applications", sec)
        if docs.get_n_items(): m.append_section("Documents", docs)
        m.append_section(None, build_menu([("Clear Menu", "shell.clear-recent")]))

    def refresh(self, force=False):
        """Show the menus of the window now in front."""
        if not self.used: return
        win = self.shell.active_window()
        xid = win.get_xid() if win else 0
        if xid == self.current and not force: return
        moved, self.current = xid != self.current, xid
        if self.dbm: self.dbm.close(); self.dbm = None
        for p in ("app", "win", "unity", "dbm"): self.bar.insert_action_group(p, None)
        name = self.shell.app_name(win)
        menubar, appm, groups = (None, None, {})
        if xid:
            menubar, appm, groups = appmenu.gtk_menus(self.bus, xid)
            for p, g in groups.items():
                self.bar.insert_action_group(p, g)
                g.list_actions()                                  # starts the subscription
            if not menubar and xid in self.registrar.menus:
                self.dbm = appmenu.DBusMenu(self.bus, *self.registrar.menus[xid])
                self.bar.insert_action_group("dbm", self.dbm.actions)
                menubar = self.dbm.menu
        if moved or menubar: self.bar.cancel()                     # an open menu would keep the size it had for the old items
        self.app_groups = groups
        self.build_app_menu(name, groups, appm)
        r = self.root_model
        r.remove_all()
        r.append_submenu(" ", self.paw_model)
        r.append_submenu(name, self.app_model)
        if menubar: r.append_section(None, menubar)
        else: r.append_section(None, self.fallback(win))
        self.decorate()
        # GTK sets its properties a moment after mapping, so look again
        if self._retry: GLib.source_remove(self._retry); self._retry = 0
        if xid and not menubar and not force: self._retry = GLib.timeout_add(700, self._again)
        if groups.get("app"):
            g = groups["app"]
            GLib.timeout_add(150, lambda: self.current == xid and self.build_app_menu(name, groups, appm) and False)

    def _again(self): self._retry = 0; self.refresh(True); return False

    def build_app_menu(self, name, groups, appm=None):
        acts = groups["app"].list_actions() if groups.get("app") else []
        m = self.app_model
        spec = []
        if "about" in acts: spec += [("About " + name, "app.about"), None]
        pref = next((p for p in ("preferences", "prefs", "settings") if p in acts), None)
        if pref: spec += [("Preferences…", "app." + pref), None]
        if name == "Finder" and "empty-trash" in acts: spec += [("Empty Trash…", "app.empty-trash"), None]
        if appm: spec += [appm, None]
        if self.shell.active_window(): spec += [("Hide " + name, "shell.hide", "<Super>h"), ("Hide Others", "shell.hide-others")]
        spec += [("Show All", "shell.show-all")]
        if name != "Finder" and self.shell.active_window(): spec += [None, ("Quit " + name, "shell.quit", "<Primary>q" if "quit" in acts else "<Super>q")]
        fill_menu(m, spec)

    def fallback(self, win):
        if not win: return Gio.Menu()
        m = Gio.Menu()
        m.append_submenu("File", build_menu([("New Window", "shell.new-window"), None, ("Close Window", "shell.close", "<Super>w")]))
        m.append_submenu("Window", build_menu([("Minimize", "shell.minimize", "<Super>m"), ("Zoom", "shell.zoom"), ("Full Screen", "shell.fullscreen"), None,
                                               ("Keep on Top", "shell.above"), ("Show on All Desktops", "shell.sticky")]))
        return m

    def decorate(self):
        kids = self.bar.get_children()
        if len(kids) < 2: return
        paw = kids[0]
        for c in paw.get_children(): paw.remove(c)
        a = Gtk.DrawingArea(); a.set_has_window(False)          # a window of its own would swallow the clicks
        a.set_size_request(18, H - 2)
        a.connect("draw", lambda w, cr: draw_logo(cr, w, paw.get_state_flags() & Gtk.StateFlags.PRELIGHT))
        paw.add(a); a.show()
        paw.get_submenu().connect("show", lambda *x: self.build_recent())
        lab = kids[1].get_child()
        if isinstance(lab, Gtk.Label):
            at = Pango.AttrList(); at.insert(Pango.attr_weight_new(Pango.Weight.BOLD)); lab.set_attributes(at)
