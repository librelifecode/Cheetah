"""Notifications (org.freedesktop.Notifications) and the volume/brightness bezel.

A notification nobody reacted to stays open, as its program sees it: its bubble goes, and
it waits in the list under the bell in the menu bar. Do Not Disturb puts it there at once."""
import os
import re
import time

import cairo
from .. import carry, config
from ..config import conf
from .. import appdb
from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, label, hbox, vbox, rounded, see_through, themed_icon

XML = """<node><interface name="org.freedesktop.Notifications">
<method name="GetCapabilities"><arg type="as" direction="out"/></method>
<method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method>
<method name="CloseNotification"><arg type="u" direction="in"/></method>
<method name="GetServerInformation"><arg type="s" direction="out"/><arg type="s" direction="out"/><arg type="s" direction="out"/><arg type="s" direction="out"/></method>
<signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal><signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal></interface></node>"""
PATH, IFACE = "/org/freedesktop/Notifications", "org.freedesktop.Notifications"
PICTURES = ("image-data", "image_data", "icon_data")
MOST = 50                                                           # missed notifications that are kept


def glass(win, radius=8, fill=None, stripes=True, edge=None):

    def draw(w, cr):
        from ..ui import dark, pinstripes
        night = dark()
        f = fill or ((.17, .175, .19, .94) if night else (.97, .98, .99, .94))
        ed = edge or ((0, 0, 0, .8) if night else (.35, .38, .45, .7))
        W, H = w.get_allocated_width(), w.get_allocated_height()
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        for k in range(8):                                    # a soft shadow inside our own margin
            rounded(cr, 9 - k, 11 - k, W - 18 + 2 * k, H - 18 + 2 * k, radius + k); cr.set_source_rgba(0, 0, 0, .035); cr.fill()
        rounded(cr, 9.5, 8.5, W - 19, H - 19, radius); cr.set_source_rgba(*f); cr.fill_preserve()
        cr.save(); cr.clip()
        if stripes and pinstripes():
            cr.set_source_rgba(*((1, 1, 1, .025) if night else (0, 0, 0, .035)))
            for y in range(8, H, 4): cr.rectangle(0, y, W, 2)
            cr.fill()
        cr.restore()
        rounded(cr, 9.5, 8.5, W - 19, H - 19, radius); cr.set_source_rgba(*ed); cr.set_line_width(1); cr.stroke()
        return False
    see_through(win, draw)


def safe_markup(s):
    """Allow the few tags the specification lists; escape everything else."""
    s = re.sub(r"<a [^>]*>|</a>|<img[^>]*>", "", s)
    try:
        Pango.parse_markup(s, -1, "\0")
        return s
    except GLib.Error: return GLib.markup_escape_text(re.sub(r"</?[biu]>", "", s))


def plain(s):
    """The words of a body, without its tags."""
    try: return Pango.parse_markup(safe_markup(s), -1, "\0")[2].strip()
    except GLib.Error: return s.strip()


class Note:
    """What a program sent."""

    def __init__(self, ident, app, icon, title, body, actions, hints, sender):
        self.ident, self.app, self.icon, self.title, self.body, self.actions, self.hints, self.sender, self.when = ident, app, icon, title, body, actions, hints, sender, time.time()

    def opens(self): return "default" in self.actions[::2]


class Bubble(Gtk.Window):
    def __init__(self, server, note, timeout):
        ident, app, icon, title, body, actions, hints = note.ident, note.app, note.icon, note.title, note.body, note.actions, note.hints
        super().__init__(type=Gtk.WindowType.POPUP, type_hint=Gdk.WindowTypeHint.NOTIFICATION)
        self.server, self.note, self.ident, self._timer = server, note, ident, 0
        glass(self)
        pic = self.picture(app, icon, hints)
        pic.set_valign(Gtk.Align.START)
        text = vbox(label(title or app, "aqua-strong", wrap=True, max_width_chars=34), spacing=2)
        if body:
            b = label(safe_markup(body), "aqua-small", markup=True, wrap=True, max_width_chars=38)
            b.set_lines(6); b.set_ellipsize(Pango.EllipsizeMode.END)
            text.pack_start(b, False, False, 0)
        pairs = [(actions[k], actions[k + 1]) for k in range(0, len(actions) - 1, 2)]
        self.default = any(k == "default" for k, _ in pairs)
        row = hbox(spacing=6)
        for k, name in pairs:
            if k == "default" or not name: continue
            bt = Gtk.Button(label=name); bt.connect("clicked", lambda w, k=k: self.act(k)); row.pack_end(bt, False, False, 0)
        if row.get_children(): text.pack_start(row, False, False, 4)
        v = hbox(pic, (text,), spacing=11)
        if isinstance(hints.get("value"), int): text.pack_start(Gtk.ProgressBar(fraction=max(0, min(1, hints["value"] / 100.0))), False, False, 4)
        v.set_margin_start(20); v.set_margin_end(22); v.set_margin_top(18); v.set_margin_bottom(20)
        self.add(v)
        self.set_size_request(320, -1)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.ENTER_NOTIFY_MASK | Gdk.EventMask.LEAVE_NOTIFY_MASK)
        self.connect("button-press-event", lambda w, e: self.act("default") if self.default and e.button == 1 else self.close(2))
        self.connect("enter-notify-event", lambda *a: self.hold())
        self.urgent = hints.get("urgency") == 2
        self.ms = timeout if timeout > 0 else 0 if timeout == 0 or self.urgent else max(2, conf.get("notifications", "seconds")) * 1000
        self.connect("leave-notify-event", lambda w, e: self.wait() if e.detail != Gdk.NotifyType.INFERIOR else None)
        self.wait()
        self.show_all()

    def picture(self, app, icon, hints):
        for k in PICTURES:
            if k in hints:
                w, h, stride, alpha, bits, ch, data = hints[k]
                try:
                    pb = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(data)), GdkPixbuf.Colorspace.RGB, alpha, bits, w, h, stride)
                    s = 44 / max(w, h)
                    return Gtk.Image.new_from_pixbuf(pb.scale_simple(max(1, int(w * s)), max(1, int(h * s)), GdkPixbuf.InterpType.BILINEAR))
                except (GLib.Error, TypeError): pass
        name = hints.get("image-path") or hints.get("image_path") or icon or hints.get("desktop-entry") or ""
        if name.startswith("file://"): name = Gio.File.new_for_uri(name).get_path() or ""
        if name.startswith("/"):
            try: return Gtk.Image.new_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_size(name, 44, 44))
            except GLib.Error: name = ""
        return themed_icon(name or "dialog-information", 44)

    def hold(self):
        if self._timer: GLib.source_remove(self._timer); self._timer = 0

    def wait(self):
        self.hold()
        if self.ms: self._timer = GLib.timeout_add(self.ms, self._expire)

    def _expire(self): self._timer = 0; self.close(1); return False

    def act(self, key):
        fn = self.server.clicks.get(self.ident)
        if fn: fn(key)
        else: self.server.emit("ActionInvoked", GLib.Variant("(us)", (self.ident, key)))
        self.close(2)

    def close(self, why):
        self.hold()
        self.server.closed(self, why)
        self.destroy()
        return True


class Notifier:
    def __init__(self, bus, monitor):
        self.bus, self.monitor, self.bubbles, self.next, self.clicks = bus, monitor, [], 1, {}       # clicks: what the shell itself does
        self.missed, self.unseen, self.listeners = [], False, []      # missed: newest first
        self.unkeep()
        bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], self.call, None, None)
        Gio.bus_own_name_on_connection(bus, IFACE, Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT | Gio.BusNameOwnerFlags.REPLACE, None, None)

    def call(self, con, sender, path, iface, method, args, inv):
        if method == "GetCapabilities": inv.return_value(GLib.Variant("(as)", (["body", "body-markup", "actions", "icon-static", "persistence"],)))
        elif method == "GetServerInformation": inv.return_value(GLib.Variant("(ssss)", ("Cheetah", "Cheetah", "1.0", "1.2")))
        elif method == "CloseNotification":
            i = args.unpack()[0]
            for b in [b for b in self.bubbles if b.ident == i]: b.close(3)
            for n in [n for n in self.missed if n.ident == i]: self.drop(n, 3)
            inv.return_value(None)
        else:
            app, rid, icon, title, body, actions, hints, timeout = args.unpack()
            inv.return_value(GLib.Variant("(u)", (self.show(app, title, body, icon, actions, hints, timeout, rid, sender=sender),)))

    # --- when the desktop is reloaded: bubbles that are on the screen go to the list
    def keep(self):
        plain = lambda h: {k: v for k, v in h.items() if isinstance(v, (str, int, float, bool))}
        rows = [n for n in [b.note for b in reversed(self.bubbles) if not b.note.hints.get("transient")] + self.missed if n.ident not in self.clicks][:MOST]
        carry.put("notifications", dict(next=self.next, unseen=self.unseen or bool(self.bubbles and rows), missed=[
            dict(ident=n.ident, app=n.app, icon=n.icon, title=n.title, body=n.body, actions=n.actions, hints=plain(n.hints), sender=n.sender, when=n.when) for n in rows]))

    def unkeep(self):
        d = carry.take("notifications")
        if not d: return
        try:
            self.next, self.unseen = d["next"], d["unseen"]
            for r in d["missed"]:
                when = r.pop("when"); n = Note(**r); n.when = when; self.missed.append(n)
        except (KeyError, TypeError) as e: print("notifications:", e)

    def senders_file(self): return os.path.join(os.path.dirname(config.path()), "notifiers")

    def senders(self):
        """Programs that have shown notifications, for System Preferences."""
        try:
            with open(self.senders_file()) as f: return [l.strip() for l in f if l.strip()]
        except OSError: return []

    def note_sender(self, app):
        if not app or "\n" in app or app in self.senders(): return
        try:
            with open(self.senders_file(), "a") as f: f.write(app + "\n")
        except OSError: pass

    def wanted(self, app):
        if not conf.get("notifications", "enabled"): return False
        return app not in [m for m in conf.get("notifications", "muted").split(";") if m]

    @staticmethod
    def held(hints): return conf.get("notifications", "quiet") and hints.get("urgency") != 2

    def show(self, app, title, body="", icon="", actions=(), hints=None, timeout=-1, replaces=0, clicked=None, sender=None):
        self.note_sender(app); hints = hints or {}
        if not self.wanted(app):
            ident = replaces or self.next
            if not replaces: self.next += 1
            for b in [b for b in self.bubbles if b.ident == replaces]: b.hold(); self.bubbles.remove(b); b.destroy()
            self.missed = [n for n in self.missed if n.ident != replaces]; self.clicks.pop(ident, None); self.tell(); self.arrange()
            GLib.idle_add(lambda: self.emit("NotificationClosed", GLib.Variant("(uu)", (ident, 3))) and False)
            return ident
        ident = replaces
        for b in [b for b in self.bubbles if b.ident == replaces]: b.hold(); self.bubbles.remove(b); b.destroy()
        if not ident: ident, self.next = self.next, self.next + 1
        if clicked: self.clicks[ident] = clicked
        note = Note(ident, app, icon, title, body, list(actions), hints, sender)
        if any(n.ident == ident for n in self.missed): self.missed = [n for n in self.missed if n.ident != ident]; self.tell()
        if self.held(hints): self.miss(note); self.arrange(); return ident
        self.bubbles.append(Bubble(self, note, timeout))
        if len(self.bubbles) > 5: self.bubbles[0].close(1)
        self.arrange()
        if conf.get("notifications", "sound") and GLib.find_program_in_path("canberra-gtk-play"):
            from ..ui import spawn
            spawn("canberra-gtk-play", "-i", "message-new-instant")
        return ident

    def arrange(self):
        m = self.monitor()
        where = conf.get("notifications", "position")
        right, bottom = "left" not in where, "bottom" in where
        y = m.y + m.height - 4 - (conf.get("dock", "size") + 24 if conf.get("dock", "position") == "bottom" and not conf.get("dock", "autohide") else 0) if bottom else m.y + 22
        for b in self.bubbles:
            w, h = b.get_preferred_size()[1].width, b.get_preferred_size()[1].height
            if bottom: y -= h - 10
            b.move(m.x + m.width - w - 4 if right else m.x + 4, y)
            if not bottom: y += h - 10

    def closed(self, b, why):
        if b in self.bubbles: self.bubbles.remove(b)
        if why == 1: self.miss(b.note)
        else: self.over(b.ident, why)
        self.arrange()

    def over(self, ident, why):
        self.clicks.pop(ident, None)
        self.emit("NotificationClosed", GLib.Variant("(uu)", (ident, why)))

    # --- the ones nobody saw
    def tell(self):
        for f in list(self.listeners): f()

    def miss(self, note):
        """Keep it, unless its program says that it is only worth a moment."""
        if note.hints.get("transient"): self.over(note.ident, 1); return
        note.hints = {k: v for k, v in note.hints.items() if k not in PICTURES}        # they can be large, and the list does not show them
        self.missed.insert(0, note); self.unseen = True
        for n in self.missed[MOST:]: self.over(n.ident, 1)
        del self.missed[MOST:]
        self.tell()

    def drop(self, note, why=2):
        if note not in self.missed: return
        self.missed.remove(note); self.over(note.ident, why); self.tell()

    def clear(self):
        for n in list(self.missed): self.drop(n)

    def seen(self):
        if self.unseen: self.unseen = False; self.tell()

    def alive(self, name):
        try: return self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner", GLib.Variant("(s)", (name,)), None, 0, 1000, None).unpack()[0]
        except GLib.Error: return False

    def app_of(self, note):
        """The program it came from, if it can be told."""
        ident = note.hints.get("desktop-entry") or ""
        a = appdb.db().get(ident if ident.endswith(".desktop") else ident + ".desktop") if ident else None
        return a or next((a for a in appdb.db().visible() if note.app and a.get_name().casefold() == note.app.casefold()), None)

    def open(self, note):
        """Chosen from the list: what a click on the bubble would have done, or else just the program."""
        fn = self.clicks.get(note.ident)
        if fn and note.opens(): fn("default")
        elif note.opens() and note.sender and self.alive(note.sender): self.emit("ActionInvoked", GLib.Variant("(us)", (note.ident, "default")))
        else:
            a = self.app_of(note)
            if a: appdb.launch(a)
        self.drop(note)

    def emit(self, sig, v): self.bus.emit_signal(None, PATH, IFACE, sig, v)


class Bezel(Gtk.Window):
    """The big translucent square that appears for volume and brightness keys."""
    def __init__(self, monitor):
        super().__init__(type=Gtk.WindowType.POPUP, type_hint=Gdk.WindowTypeHint.NOTIFICATION, app_paintable=True)
        self.monitor, self.kind, self.value, self.alpha, self._timer = monitor, "volume", 0, 0, 0
        self.set_size_request(200, 200)
        see_through(self, self.draw)
        self.connect("realize", lambda w: w.get_window().input_shape_combine_region(cairo.Region(), 0, 0))

    def flash(self, kind, value):
        self.kind, self.value, self.alpha = kind, value, 1.0
        m = self.monitor()
        self.move(m.x + (m.width - 200) // 2, m.y + int(m.height * .68) - 100)
        self.show(); self.queue_draw()
        if self._timer: GLib.source_remove(self._timer)
        self._timer = GLib.timeout_add(1100, self.fade)

    def fade(self):
        self.alpha -= .12
        if self.alpha <= 0: self._timer = 0; self.hide(); return False
        self.queue_draw()
        self._timer = GLib.timeout_add(30, self.fade)
        return False

    def draw(self, w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        cr.push_group()
        rounded(cr, 0, 0, 200, 200, 22); cr.set_source_rgba(.1, .11, .14, .45); cr.fill()
        cr.set_source_rgba(1, 1, 1, .92)
        if self.kind == "brightness":
            import math
            cr.arc(100, 82, 20, 0, 7); cr.fill(); cr.set_line_width(7); cr.set_line_cap(cairo.LINE_CAP_ROUND)
            for k in range(8): a = k * math.pi / 4; cr.move_to(100 + 32 * math.cos(a), 82 + 32 * math.sin(a)); cr.line_to(100 + 44 * math.cos(a), 82 + 44 * math.sin(a)); cr.stroke()
        else:
            for k, p in enumerate(((48, 68), (66, 68), (92, 44), (92, 120), (66, 96), (48, 96))): (cr.line_to if k else cr.move_to)(*p)
            cr.close_path(); cr.fill(); cr.set_line_width(7); cr.set_line_cap(cairo.LINE_CAP_ROUND)
            if self.kind == "muted" or self.value <= 0:
                cr.move_to(110, 68); cr.line_to(138, 96); cr.move_to(138, 68); cr.line_to(110, 96); cr.stroke()
            else:
                for k in range(1 + (self.value > 33) + (self.value > 66)): cr.new_path(); cr.arc(90, 82, 24 + 15 * k, -.75, .75); cr.stroke()
        on = 0 if self.kind == "muted" else round(self.value / 100.0 * 16)
        for k in range(16): cr.rectangle(24 + k * 9.6, 156, 7.6, 10); cr.set_source_rgba(1, 1, 1, .92 if k < on else .18); cr.fill()
        cr.pop_group_to_source(); cr.paint_with_alpha(max(0, self.alpha))
        return True
