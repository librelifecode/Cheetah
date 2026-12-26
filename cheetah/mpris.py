"""MPRIS: lets media keys, the menu bar and phones control Player."""
from gi.repository import Gio, GLib

from .webvideo import plain

XML = """<node><interface name='org.mpris.MediaPlayer2'><method name='Raise'/><method name='Quit'/><property name='CanQuit' type='b' access='read'/><property name='CanRaise' type='b' access='read'/><property name='HasTrackList' type='b' access='read'/><property name='Identity' type='s' access='read'/><property name='DesktopEntry' type='s' access='read'/><property name='SupportedUriSchemes' type='as' access='read'/><property name='SupportedMimeTypes' type='as' access='read'/></interface>
<interface name='org.mpris.MediaPlayer2.Player'><method name='Next'/><method name='Previous'/><method name='Pause'/><method name='PlayPause'/><method name='Stop'/><method name='Play'/><method name='Seek'><arg type='x' direction='in'/></method><method name='SetPosition'><arg type='o' direction='in'/><arg type='x' direction='in'/></method><method name='OpenUri'><arg type='s' direction='in'/></method><signal name='Seeked'><arg type='x'/></signal>
<property name='PlaybackStatus' type='s' access='read'/><property name='Rate' type='d' access='read'/><property name='Metadata' type='a{sv}' access='read'/><property name='Volume' type='d' access='readwrite'/><property name='Position' type='x' access='read'/><property name='MinimumRate' type='d' access='read'/><property name='MaximumRate' type='d' access='read'/><property name='CanGoNext' type='b' access='read'/><property name='CanGoPrevious' type='b' access='read'/><property name='CanPlay' type='b' access='read'/><property name='CanPause' type='b' access='read'/><property name='CanSeek' type='b' access='read'/><property name='CanControl' type='b' access='read'/></interface></node>"""
PATH, PLAYER = "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player"


class Mpris:
    """Lets media keys, panels and phones control the player."""

    def __init__(self, app):
        self.app, self.bus, self.last = app, None, None
        try: self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        except GLib.Error: return
        for i in Gio.DBusNodeInfo.new_for_xml(XML).interfaces: self.bus.register_object(PATH, i, self.call, self.prop, self.put)
        Gio.bus_own_name_on_connection(self.bus, "org.mpris.MediaPlayer2.cheetah", Gio.BusNameOwnerFlags.NONE, None, None)

    def win(self): return self.app.player()

    def values(self):
        w = self.win(); on = bool(w and w.uri); m = {}
        if on:
            m = {"mpris:trackid": GLib.Variant("o", "/org/cheetah/Player/track"), "xesam:title": GLib.Variant("s", w.title_text()), "xesam:url": GLib.Variant("s", plain(w.uri))}
            if w.length: m["mpris:length"] = GLib.Variant("x", w.length // 1000)
            if w.tags.get("artist"): m["xesam:artist"] = GLib.Variant("as", [w.tags["artist"]])
            if w.tags.get("album"): m["xesam:album"] = GLib.Variant("s", w.tags["album"])
            if w.cover_uri: m["mpris:artUrl"] = GLib.Variant("s", w.cover_uri)
        some = bool(w and len(w.store)); V = GLib.Variant
        return {"PlaybackStatus": V("s", w.want.capitalize() if w else "Stopped"), "Metadata": V("a{sv}", m), "Volume": V("d", w.vol.get_value() if w else 0.0), "CanGoNext": V("b", some), "CanGoPrevious": V("b", some), "CanPlay": V("b", some), "CanPause": V("b", some), "CanSeek": V("b", on),
                "Rate": V("d", w.speed if w else 1.0)}

    def prop(self, c, s, p, i, n):
        V, w = GLib.Variant, self.win()
        fixed = {"CanQuit": V("b", True), "CanRaise": V("b", True), "HasTrackList": V("b", False), "Identity": V("s", "Player"), "DesktopEntry": V("s", "org.cheetah.Player"), "SupportedUriSchemes": V("as", ["file", "http", "https"]), "SupportedMimeTypes": V("as", []), "MinimumRate": V("d", .5), "MaximumRate": V("d", 2.0), "CanControl": V("b", True)}
        if n == "Position": return V("x", w.position() // 1000 if w and w.uri else 0)
        return fixed.get(n) or self.values().get(n)

    def put(self, c, s, p, i, n, v):
        w = self.win()
        if n == "Volume" and w: w.vol.set_value(v.get_double()); return True
        return False

    def call(self, c, s, p, i, m, args, inv):
        w = self.win(); a = args.unpack()
        if m == "Quit": self.app.act_quit()
        elif m == "OpenUri": self.app.open_files([Gio.File.new_for_uri(a[0]).get_path() or a[0]])
        elif w:
            if m == "Raise": w.present()
            elif m == "PlayPause": w.act_play()
            elif m == "Play": w.want != "playing" and w.act_play()
            elif m == "Pause": w.want == "playing" and w.act_play()
            elif m == "Stop": w.act_stop()
            elif m == "Next": w.act_next()
            elif m == "Previous": w.act_previous()
            elif m == "Seek": w.seek(w.position() + a[0] * 1000)
            elif m == "SetPosition": w.seek(a[1] * 1000)
        inv.return_value(None)

    def changed(self):
        if not self.bus: return
        v = self.values(); k = str({n: x.print_(False) for n, x in v.items()})
        if k == self.last: return
        self.last = k
        self.bus.emit_signal(None, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged", GLib.Variant("(sa{sv}as)", (PLAYER, v, [])))

    def seeked(self, ns): self.bus and self.bus.emit_signal(None, PATH, PLAYER, "Seeked", GLib.Variant("(x)", (int(max(0, ns)) // 1000,)))
