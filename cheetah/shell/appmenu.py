"""Finds the menus of whichever window is in front.

GTK programs publish GMenus and name them in window properties. Qt programs
(and others) publish a DBusMenu and tell the com.canonical.AppMenu.Registrar,
which lives here. Both end up as a Gio.Menu plus action groups."""
from gi.repository import Gio, GLib

from .. import x11

REG_XML = """<node><interface name="com.canonical.AppMenu.Registrar">
<method name="RegisterWindow"><arg type="u" direction="in"/><arg type="o" direction="in"/></method>
<method name="UnregisterWindow"><arg type="u" direction="in"/></method>
<method name="GetMenuForWindow"><arg type="u" direction="in"/><arg type="s" direction="out"/><arg type="o" direction="out"/></method>
<method name="GetMenus"><arg type="a(uso)" direction="out"/></method>
<signal name="WindowRegistered"><arg type="u"/><arg type="s"/><arg type="o"/></signal>
<signal name="WindowUnregistered"><arg type="u"/></signal></interface></node>"""


class Registrar:
    def __init__(self, bus, changed):
        self.menus, self.changed, self.bus = {}, changed, bus
        info = Gio.DBusNodeInfo.new_for_xml(REG_XML).interfaces[0]
        bus.register_object("/com/canonical/AppMenu/Registrar", info, self._call, None, None)
        Gio.bus_own_name_on_connection(bus, "com.canonical.AppMenu.Registrar", Gio.BusNameOwnerFlags.NONE, None, None)
        bus.signal_subscribe("org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", None, 0, self._gone)

    def _call(self, con, sender, path, iface, method, args, inv):
        a = args.unpack()
        if method == "RegisterWindow":
            self.menus[a[0]] = (sender, a[1])
            inv.return_value(None)
            con.emit_signal(None, path, iface, "WindowRegistered", GLib.Variant("(uso)", (a[0], sender, a[1])))
            self.changed()
        elif method == "UnregisterWindow":
            self.menus.pop(a[0], None)
            inv.return_value(None)
            self.changed()
        elif method == "GetMenuForWindow":
            s, p = self.menus.get(a[0], ("", "/"))
            inv.return_value(GLib.Variant("(so)", (s, p)))
        else: inv.return_value(GLib.Variant("(a(uso))", ([(w, s, p) for w, (s, p) in self.menus.items()],)))

    def _gone(self, con, s, p, i, sig, args):
        name, old, new = args.unpack()
        if new: return
        for w in [w for w, (o, _) in self.menus.items() if o == name]: del self.menus[w]


class DBusMenu:
    """Mirrors a com.canonical.dbusmenu tree into a Gio.Menu."""
    IFACE = "com.canonical.dbusmenu"

    def __init__(self, bus, owner, path, changed=None, bar=True):
        self.bus, self.owner, self.path, self.changed, self.bar = bus, owner, path, changed, bar
        self.menu, self.actions = Gio.Menu(), Gio.SimpleActionGroup()
        self._timer = 0
        self._subs = [bus.signal_subscribe(owner, self.IFACE, s, path, None, 0, lambda *a: self.refresh_soon()) for s in ("LayoutUpdated", "ItemsPropertiesUpdated")]
        self.refresh()

    def close(self):
        for s in self._subs: self.bus.signal_unsubscribe(s)
        self._subs = []
        if self._timer: GLib.source_remove(self._timer); self._timer = 0

    def refresh_soon(self):
        if not self._timer: self._timer = GLib.timeout_add(60, self._tick)

    def _tick(self): self._timer = 0; self.refresh(); return False

    def _send(self, method, args, reply=None, done=None):
        def fin(c, r):
            try: v = c.call_finish(r)
            except GLib.Error: return
            if done and (self._subs or method == "Event"): done(v.unpack())
        self.bus.call(self.owner, self.path, self.IFACE, method, args, reply, 0, 1500, None, fin)

    def refresh(self):
        self._send("GetLayout", GLib.Variant("(iias)", (0, -1, [])), GLib.VariantType("(u(ia{sv}av))"), self._layout)

    def _layout(self, v):
        for n in list(self.actions.list_actions()): self.actions.remove_action(n)
        self.menu.remove_all()
        self._fill(self.menu, v[1][2], self.bar)
        if self.changed: self.changed()

    def _fill(self, menu, kids, top=False):
        sec = menu if top else Gio.Menu()
        for ident, props, sub in kids:
            if not props.get("visible", True): continue
            if props.get("type") == "separator":
                if not top:
                    if sec.get_n_items(): menu.append_section(None, sec)
                    sec = Gio.Menu()
                continue
            name = "i%d" % ident
            it = Gio.MenuItem.new(props.get("label", ""), None)
            if props.get("children-display") == "submenu" or sub:
                m = Gio.Menu()
                self._fill(m, sub)
                it.set_submenu(m)
                it.set_attribute_value("submenu-action", GLib.Variant("s", "dbm.open%d" % ident))
                a = Gio.SimpleAction.new_stateful("open%d" % ident, None, GLib.Variant("b", False))
                a.connect("change-state", lambda a, s, i=ident: (a.set_state(s), self._open(i, s.unpack())))
                self.actions.add_action(a)
            else:
                kind = props.get("toggle-type")
                if kind: a = Gio.SimpleAction.new_stateful(name, None, GLib.Variant("b", props.get("toggle-state") == 1))
                else: a = Gio.SimpleAction.new(name, None)
                a.set_enabled(props.get("enabled", True))
                a.connect("activate", lambda a, p, i=ident: self._send("Event", GLib.Variant("(isvu)", (i, "clicked", GLib.Variant("i", 0), 0))))
                self.actions.add_action(a)
                it.set_detailed_action("dbm." + name)
                # no icons: menus of 2001 had none, and the names Qt and KDE programs ask for are often missing from the theme
                keys = props.get("shortcut")
                if keys and keys[0]:
                    mods = {"Control": "<Primary>", "Alt": "<Alt>", "Shift": "<Shift>", "Super": "<Super>"}
                    it.set_attribute_value("accel", GLib.Variant("s", "".join(mods.get(k, "") for k in keys[0][:-1]) + keys[0][-1]))
            sec.append_item(it)
        if not top and sec.get_n_items(): menu.append_section(None, sec)

    def _open(self, ident, is_open):
        if is_open: self._send("AboutToShow", GLib.Variant("(i)", (ident,)), None, lambda v: v and v[0] and self.refresh_soon())
        self._send("Event", GLib.Variant("(isvu)", (ident, "opened" if is_open else "closed", GLib.Variant("i", 0), 0)))


def gtk_menus(bus, xid):
    """(menubar, app menu, {prefix: action group}) from GTK window properties."""
    owner = x11.text(xid, "_GTK_UNIQUE_BUS_NAME")
    if not owner: return None, None, {}
    prop = lambda n: x11.text(xid, n)
    groups = {}
    for prefix, p in (("app", "_GTK_APPLICATION_OBJECT_PATH"), ("win", "_GTK_WINDOW_OBJECT_PATH"), ("unity", "_UNITY_OBJECT_PATH")):
        path = prop(p)
        if path and path.startswith("/"): groups[prefix] = Gio.DBusActionGroup.get(bus, owner, path)
    model = lambda p: Gio.DBusMenuModel.get(bus, owner, prop(p)) if (prop(p) or "").startswith("/") else None
    return model("_GTK_MENUBAR_OBJECT_PATH"), model("_GTK_APP_MENU_OBJECT_PATH"), groups
