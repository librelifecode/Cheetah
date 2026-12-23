"""Tray icons: StatusNotifierItem over D-Bus, and classic XEmbed icons hosted
by the cheetah-tray helper."""
import os

from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk
from .appmenu import DBusMenu

WATCHER = """<node><interface name="org.kde.StatusNotifierWatcher">
<method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method><method name="RegisterStatusNotifierHost"><arg type="s" direction="in"/></method>
<property name="RegisteredStatusNotifierItems" type="as" access="read"/><property name="IsStatusNotifierHostRegistered" type="b" access="read"/><property name="ProtocolVersion" type="i" access="read"/>
<signal name="StatusNotifierItemRegistered"><arg type="s"/></signal><signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal><signal name="StatusNotifierHostRegistered"/></interface></node>"""
ITEM = "org.kde.StatusNotifierItem"


class Item(Gtk.EventBox):
    def __init__(self, bus, owner, path):
        super().__init__()
        self.bus, self.owner, self.path, self.menu, self.dbm, self.props = bus, owner, path, None, None, {}
        self.image = Gtk.Image()
        self.image.set_pixel_size(16)
        self.image.set_margin_start(4); self.image.set_margin_end(4)
        self.set_visible_window(False)
        self.add(self.image)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.SCROLL_MASK)
        self.connect("button-press-event", self.press)
        self.connect("scroll-event", self.scroll)
        self.sub = bus.signal_subscribe(owner, ITEM, None, path, None, 0, lambda *a: self.read())
        self.read()
        self.show_all()

    def read(self):
        def got(c, r):
            try: self.props = c.call_finish(r).unpack()[0]
            except GLib.Error: return
            self.update()
        self.bus.call(self.owner, self.path, "org.freedesktop.DBus.Properties", "GetAll", GLib.Variant("(s)", (ITEM,)), GLib.VariantType("(a{sv})"), 0, 3000, None, got)

    def update(self):
        p = self.props
        attention = p.get("Status") == "NeedsAttention"
        name = (attention and p.get("AttentionIconName")) or p.get("IconName") or ""
        self.set_visible(p.get("Status") != "Passive")
        if p.get("IconThemePath"):
            t = Gtk.IconTheme.get_default()
            if p["IconThemePath"] not in t.get_search_path(): t.append_search_path(p["IconThemePath"])
        if name.startswith("/") and os.path.exists(name):
            try: self.image.set_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_size(name, 16, 16))
            except GLib.Error: pass
        elif name: self.image.set_from_icon_name(name, Gtk.IconSize.MENU); self.image.set_pixel_size(16)
        else:
            pix = (attention and p.get("AttentionIconPixmap")) or p.get("IconPixmap") or []
            if pix:
                w, h, data = min(pix, key=lambda q: abs(q[0] - 22))
                b = bytearray(data)
                b[0::4], b[1::4], b[2::4], b[3::4] = b[1::4], b[2::4], b[3::4], b[0::4]          # ARGB -> RGBA
                pb = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(b)), GdkPixbuf.Colorspace.RGB, True, 8, w, h, w * 4)
                self.image.set_from_pixbuf(pb.scale_simple(16, 16, GdkPixbuf.InterpType.BILINEAR))
        tip = p.get("ToolTip")
        self.set_tooltip_text((tip[2] if tip and len(tip) > 2 and tip[2] else None) or p.get("Title") or None)
        if p.get("Menu") and p["Menu"] not in ("/", "/NO_DBUSMENU") and not self.dbm: self.dbm = DBusMenu(self.bus, self.owner, p["Menu"], bar=False)

    def call(self, m, *a):
        def done(c, r):
            try: c.call_finish(r)
            except GLib.Error:
                if m == "Activate": self.popup(None)
        self.bus.call(self.owner, self.path, ITEM, m, GLib.Variant("(ii)" if m != "Scroll" else "(is)", a), None, 0, 3000, None, done)

    def popup(self, e):
        if not self.dbm: return False
        self.menu = Gtk.Menu.new_from_model(self.dbm.menu)
        self.menu.get_style_context().add_class("from-bar")
        self.menu.attach_to_widget(self, None)
        self.menu.insert_action_group("dbm", self.dbm.actions)
        self.dbm._send("AboutToShow", GLib.Variant("(i)", (0,)))
        self.menu.popup_at_widget(self, Gdk.Gravity.SOUTH_WEST, Gdk.Gravity.NORTH_WEST, e)
        return True

    def press(self, w, e):
        x, y = int(e.x_root), int(e.y_root)
        if e.button == 1 and not self.props.get("ItemIsMenu"): self.call("Activate", x, y)
        elif e.button == 2: self.call("SecondaryActivate", x, y)
        elif not self.popup(e): self.call("ContextMenu", x, y)
        return True

    def scroll(self, w, e):
        d = {Gdk.ScrollDirection.UP: (-1, "vertical"), Gdk.ScrollDirection.DOWN: (1, "vertical"), Gdk.ScrollDirection.LEFT: (-1, "horizontal"), Gdk.ScrollDirection.RIGHT: (1, "horizontal")}.get(e.direction)
        if d: self.call("Scroll", d[0] * 120, d[1])
        return True

    def close(self):
        self.bus.signal_unsubscribe(self.sub)
        if self.dbm: self.dbm.close()
        self.destroy()


class TrayArea(Gtk.Box):
    def __init__(self, bus):
        super().__init__()
        self.bus, self.items = bus, {}
        info = Gio.DBusNodeInfo.new_for_xml(WATCHER).interfaces[0]
        bus.register_object("/StatusNotifierWatcher", info, self.call, self.prop, None)
        Gio.bus_own_name_on_connection(bus, "org.kde.StatusNotifierWatcher", 0, lambda *a: bus.emit_signal(None, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "StatusNotifierHostRegistered", None), None)
        bus.signal_subscribe("org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged", "/org/freedesktop/DBus", None, 0, self.gone)
        self.show()

    def call(self, con, sender, path, iface, method, args, inv):
        inv.return_value(None)
        if method != "RegisterStatusNotifierItem": return
        s = args.unpack()[0]
        owner, p = (sender, s) if s.startswith("/") else (s if s.startswith(":") else sender, "/StatusNotifierItem")
        key = (owner, p)
        if key in self.items: return
        self.items[key] = Item(self.bus, owner, p)
        self.pack_start(self.items[key], False, False, 0)
        self.emit_changed("StatusNotifierItemRegistered", owner + p)

    def prop(self, con, sender, path, iface, name):
        return {"RegisteredStatusNotifierItems": GLib.Variant("as", [o + p for o, p in self.items]), "IsStatusNotifierHostRegistered": GLib.Variant("b", True), "ProtocolVersion": GLib.Variant("i", 0)}[name]

    def emit_changed(self, sig, s): self.bus.emit_signal(None, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", sig, GLib.Variant("(s)", (s,)))

    def gone(self, con, s, p, i, sig, args):
        name, old, new = args.unpack()
        if new: return
        for k in [k for k in self.items if k[0] == name]:
            self.items.pop(k).close()
            self.emit_changed("StatusNotifierItemUnregistered", k[0] + k[1])


class XTray(Gtk.Box):
    """A socket for the helper's window, resized as icons come and go."""
    def __init__(self):
        super().__init__()
        self.socket, self.proc = None, None
        self.connect("map", lambda *a: self.start())

    def start(self):
        if self.proc: return
        self.look = self.wanted()
        try: self.proc = Gio.Subprocess.new(["cheetah-tray"] + [o for o, on in zip(("--dark", "--plain"), self.look) if on], Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE)
        except GLib.Error: return
        s = Gio.DataInputStream.new(self.proc.get_stdout_pipe())
        s.read_line_async(0, None, self.line)

    @staticmethod
    def wanted():
        from ..ui import dark, pinstripes
        return dark(), not pinstripes()

    def follow(self):
        """Tell the helper which pinstripes to paint."""
        if not self.proc or self.wanted() == self.look: return
        self.look = night, plain = self.wanted()
        try: self.proc.get_stdin_pipe().write_all((b"dark" if night else b"light") + (b" plain" if plain else b"") + b"\n", None)
        except GLib.Error: pass

    def line(self, st, res):
        try: l = st.read_line_finish_utf8(res)[0]
        except GLib.Error: l = None
        if l is None:
            if self.socket: self.socket.destroy(); self.socket = None
            return
        k, v = l.split()
        if k == "window":
            self.socket = Gtk.Socket()
            self.pack_start(self.socket, False, False, 0)
            self.socket.connect("plug-removed", lambda *a: True)
            self.socket.set_size_request(1, 22)
            self.socket.show()
            self.socket.add_id(int(v))
        elif self.socket: self.socket.set_size_request(max(1, int(v)), 22)
        st.read_line_async(0, None, self.line)
