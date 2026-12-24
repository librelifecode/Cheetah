"""Tells other programs whether the desktop is light or dark.

Browsers, newer GTK programs and Flatpaks do not look at the theme. They ask the desktop
portal, which asks us, because data/etc/cheetah.portal and cheetah-portals.conf say so."""
import fnmatch

from gi.repository import Gio, GLib

NAME, PATH, IFACE = "org.freedesktop.impl.portal.desktop.cheetah", "/org/freedesktop/portal/desktop", "org.freedesktop.impl.portal.Settings"
XML = """<node><interface name='%s'><method name='ReadAll'><arg type='as' direction='in'/><arg type='a{sa{sv}}' direction='out'/></method>
<method name='Read'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>
<signal name='SettingChanged'><arg type='s'/><arg type='s'/><arg type='v'/></signal><property name='version' type='u' access='read'/></interface></node>""" % IFACE
SPACE, KEY = "org.freedesktop.appearance", "color-scheme"
DARK, LIGHT = 1, 2                                                  # as the portal numbers them; 0 is "no preference"


class Settings:
    def __init__(self, bus, conf):
        self.bus, self.conf, self.told = bus, conf, self.scheme(conf)
        bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], self.call, lambda *a: GLib.Variant("u", 1), None)
        Gio.bus_own_name_on_connection(bus, NAME, Gio.BusNameOwnerFlags.NONE, None, None)

    @staticmethod
    def scheme(conf): return DARK if conf.get("appearance", "dark") else LIGHT

    def value(self): return GLib.Variant("u", self.scheme(self.conf))

    def call(self, con, sender, path, iface, method, args, inv):
        a = args.unpack()
        if method == "ReadAll":
            wanted = not a[0] or any(not p or fnmatch.fnmatchcase(SPACE, p) for p in a[0])
            inv.return_value(GLib.Variant("(a{sa{sv}})", ({SPACE: {KEY: self.value()}} if wanted else {},)))
        elif a == (SPACE, KEY): inv.return_value(GLib.Variant("(v)", (self.value(),)))
        else: inv.return_dbus_error("org.freedesktop.portal.Error.NotFound", "Requested setting not found")

    def changed(self):
        """The settings file was written; tell programs that are running if this is what changed."""
        now = self.scheme(self.conf)
        if now == self.told: return
        self.told = now
        self.bus.emit_signal(None, PATH, IFACE, "SettingChanged", GLib.Variant("(ssv)", (SPACE, KEY, self.value())))
