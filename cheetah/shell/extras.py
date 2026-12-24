"""Menu extras: workspaces, network, volume, battery and the clock."""
import math
import shutil
import time

import cairo
from .. import netman
from ..ui import Gdk, Gio, GLib, Gtk, Pango, accent_rgb, ask_text, dark, first_weekday, mask_icon, run_async, spawn
from ..config import conf

LIGHT_INK, DARK_INK = (.08, .08, .10), (.90, .90, .92)


class _Ink(tuple):
    """The colour for the menu bar's own drawings; follows dark mode."""
    def __iter__(self): return iter(DARK_INK if dark() else LIGHT_INK)
    def __len__(self): return 3
    def __getitem__(self, k): return (DARK_INK if dark() else LIGHT_INK)[k]


INK = _Ink()


class Extra:
    key = ""

    def __init__(self, shell):
        self.shell = shell
        self.item = Gtk.MenuItem()
        self.item.get_style_context().add_class("menuextra")
        self.menu = Gtk.Menu()
        self.item.set_submenu(self.menu)
        self.menu.connect("show", self._show)
        self.item.set_no_show_all(True)

    def wanted(self): return conf.get("menubar", self.key)
    def update_visible(self): self.item.set_visible(self.wanted())

    def icon(self, w, draw):
        a = Gtk.DrawingArea()
        a.set_size_request(w, 20)

        def d(wd, cr):
            sel = self.item.get_state_flags() & (Gtk.StateFlags.PRELIGHT | Gtk.StateFlags.SELECTED)
            cr.set_source_rgb(*((1, 1, 1) if sel else INK))
            draw(cr, a.get_allocated_width(), a.get_allocated_height())
        a.connect("draw", d)
        self.item.add(a)
        a.show()
        self.area = a

    def _show(self, *a):
        for c in self.menu.get_children(): self.menu.remove(c)
        self.fill()
        self.menu.show_all()

    def add(self, text, fn=None, checked=None, enabled=True, icon=None):
        if checked is not None: i = Gtk.CheckMenuItem(label=text, active=checked)
        else: i = Gtk.MenuItem(label=text)
        if fn: i.connect("activate", lambda *a: fn())
        i.set_sensitive(enabled and (fn is not None))
        self.menu.append(i)
        return i

    def line(self): self.menu.append(Gtk.SeparatorMenuItem())
    def fill(self): pass


class Workspaces(Extra):
    key = "workspaces"

    def __init__(self, shell):
        super().__init__(shell)
        self.icon(22, self.draw)
        shell.screen.connect("active-workspace-changed", lambda *a: self.area.queue_draw())
        for s in ("workspace-created", "workspace-destroyed"): shell.screen.connect(s, lambda *a: self.update_visible())
        self.item.add_events(Gdk.EventMask.SCROLL_MASK)
        self.item.connect("scroll-event", lambda w, e: self.step(1 if e.direction == Gdk.ScrollDirection.DOWN else -1))

    def wanted(self): return super().wanted() and self.shell.screen.get_workspace_count() > 1
    def current(self):
        w = self.shell.screen.get_active_workspace()
        return w.get_number() if w else 0

    def step(self, d):
        n = self.shell.screen.get_workspace_count()
        self.go((self.current() + d) % n)
        return True

    def go(self, i): self.shell.screen.get_workspace(i).activate(Gtk.get_current_event_time())

    def draw(self, cr, w, h):
        cr.set_line_width(1)
        cr.rectangle(3.5, 4.5, 15, 11); cr.stroke()
        cr.select_font_face("DejaVu Sans", 0, 1); cr.set_font_size(9)
        t = str(self.current() + 1); e = cr.text_extents(t)
        cr.move_to(11 - e.width / 2 - e.x_bearing, 13.4); cr.show_text(t)

    def fill(self):
        for i in range(self.shell.screen.get_workspace_count()):
            n = sum(1 for w in self.shell.windows() if w.get_workspace() and w.get_workspace().get_number() == i)
            self.add("Desktop %d%s" % (i + 1, "  (%d window%s)" % (n, "" if n == 1 else "s") if n else ""), lambda i=i: self.go(i), checked=i == self.current())
        self.line()
        self.add("Window Preferences…", lambda: self.shell.preferences("windows"))


class VSlider(Gtk.MenuItem):
    """A vertical slider that works inside a menu, like the original."""
    def __init__(self, get, put):
        super().__init__()
        self.get, self.put, self.down = get, put, False
        a = Gtk.DrawingArea()
        a.set_size_request(24, 116)
        a.connect("draw", self.draw)
        self.add(a)
        self.area = a
        for ev, fn in (("button-press-event", self.press), ("button-release-event", self.release), ("motion-notify-event", self.motion), ("scroll-event", self.scroll)): self.connect(ev, fn)
        self.add_events(Gdk.EventMask.SCROLL_MASK | Gdk.EventMask.POINTER_MOTION_MASK)

    def value(self, e):
        top = self.area.translate_coordinates(self, 0, 0)[1] if self.area.get_mapped() else 0
        return max(0, min(100, 100 * (1 - (e.y - top - 10) / 96.0)))

    def press(self, w, e): self.down = True; self.put(self.value(e)); self.area.queue_draw(); return True
    def release(self, w, e): self.down = False; return True
    def motion(self, w, e):
        if self.down: self.put(self.value(e)); self.area.queue_draw()
        return self.down
    def scroll(self, w, e): self.put(max(0, min(100, self.get() + (5 if e.direction == Gdk.ScrollDirection.UP else -5)))); self.area.queue_draw(); return True

    def draw(self, w, cr):
        W = w.get_allocated_width()
        st = w.get_style_context()
        cx = W / 2
        g = cairo.LinearGradient(cx - 3, 0, cx + 3, 0); g.add_color_stop_rgb(0, .6, .6, .62); g.add_color_stop_rgb(1, .92, .92, .93)
        cr.rectangle(cx - 2.5, 8, 5, 100); cr.set_source(g); cr.fill_preserve(); cr.set_source_rgba(.35, .35, .38, .9); cr.set_line_width(1); cr.stroke()
        y = 106 - self.get() * .96
        r, gg, b = accent_rgb()
        cr.arc(cx, y, 7, 0, 7)
        g = cairo.LinearGradient(0, y - 7, 0, y + 7)
        for o, k in ((0, .25), (.5, 0), (1, .7)): g.add_color_stop_rgb(o, r + (1 - r) * k, gg + (1 - gg) * k, b + (1 - b) * k)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(r * .4, gg * .4, b * .4); cr.stroke()
        cr.save(); cr.translate(cx, y - 3); cr.scale(4.6, 2.4); cr.arc(0, 0, 1, 0, 7); cr.restore(); cr.set_source_rgba(1, 1, 1, .75); cr.fill()
        return False


class Volume(Extra):
    key = "volume"

    def __init__(self, shell):
        super().__init__(shell)
        self.audio = shell.audio
        self.icon(22, self.draw)
        self.audio.listeners.append(lambda: (self.area.queue_draw(), self.update_visible()))
        self.item.add_events(Gdk.EventMask.SCROLL_MASK)
        self.item.connect("scroll-event", lambda w, e: (self.audio.set(self.audio.volume + (5 if e.direction == Gdk.ScrollDirection.UP else -5)), True)[1])

    def wanted(self): return super().wanted() and self.audio.ok and bool(self.audio.sinks)

    def draw(self, cr, w, h):
        v = self.audio.volume
        level = "muted" if self.audio.muted or v == 0 else ("low", "medium", "high")[(v > 33) + (v > 66)]
        mask_icon(cr, self.area, "audio-volume-%s-panel" % level, 0, -1, 22)

    def fill(self):
        self.menu.append(VSlider(lambda: self.audio.volume, self.audio.set))
        self.add("Mute", self.audio.mute, checked=self.audio.muted)
        if len(self.audio.sinks) > 1:
            self.line()
            for n, d in self.audio.sinks: self.add(d, lambda n=n: self.audio.choose(n), checked=n == self.audio.default)
        self.line()
        self.add("Sound Preferences…", lambda: self.shell.preferences("sound"))


class Network(Extra):
    key = "network"

    def __init__(self, shell):
        super().__init__(shell)
        self.have = netman.have
        self.devices, self.nets, self.radio, self._timer, self.busy = [], [], True, 0, False
        self.icon(22, self.draw)
        if self.have:
            self.refresh()
            Gio.bus_get(Gio.BusType.SYSTEM, None, self._bus)

    def _bus(self, src, res):
        try: self.bus = Gio.bus_get_finish(res)
        except GLib.Error: return
        self.bus.signal_subscribe("org.freedesktop.NetworkManager", "org.freedesktop.DBus.Properties", "PropertiesChanged", "/org/freedesktop/NetworkManager", None, 0, lambda *a: self.soon())

    def soon(self):
        if not self._timer: self._timer = GLib.timeout_add(700, self._tick)

    def _tick(self): self._timer = 0; self.refresh(); return False
    def wanted(self): return super().wanted() and self.have and bool(self.devices)
    def wifi(self): return next((d for d in self.devices if d[1] == "wifi"), None)
    def wired(self): return next((d for d in self.devices if d[1] == "ethernet" and d[2].startswith("connected")), None)

    def refresh(self):
        def dev(rows):
            self.devices = [p for p in rows if p[1] in ("wifi", "ethernet")]
            self.update_visible()
            if self.wifi(): netman.networks(nets)
            self.area.queue_draw()

        def nets(rows): self.nets = rows; self.area.queue_draw()
        netman.devices(dev); netman.radio(lambda on: setattr(self, "radio", on))

    def draw(self, cr, w, h):
        cur = next((n for n in self.nets if n[1]), None)
        if not self.wifi() or (self.wired() and not cur): name = "nm-device-wired" if self.wired() else "nm-no-connection"
        else: name = "nm-signal-%s" % ("00" if not cur else ("25", "50", "75", "100")[(cur[2] > 30) + (cur[2] > 55) + (cur[2] > 75)])
        mask_icon(cr, self.area, name, 0, -1, 22)

    def fill(self):
        run_async(["nmcli", "dev", "wifi", "rescan"], lambda *a: self.soon())
        w = self.wired()
        if w: self.add("Ethernet: " + (w[3] or "connected"))
        if self.wifi():
            if w: self.line()
            self.add("Wi-Fi: " + ("On" if self.radio else "Off"))
            self.add("Turn Wi-Fi " + ("Off" if self.radio else "On"), lambda: netman.change(["radio", "wifi", "off" if self.radio else "on"], lambda *a: self.soon()))
            if self.radio:
                self.line()
                for s, used, sig, sec in self.nets[:14]:
                    self.add("%s   %s%s" % (s, netman.bars(sig), "  🔒" if sec and sec != "--" else ""), lambda s=s, sec=sec, used=used: None if used else self.join(s, sec), checked=used)
                if not self.nets: self.add("No networks found")
                self.line()
                self.add("Join Other Network…", self.other)
        if not w and not self.wifi(): self.add("Ethernet: not connected")
        self.line()
        self.add("Network Preferences…", lambda: self.shell.preferences("network"))

    def other(self): ask_text(None, "Enter the name of the network to join.", ok="Join", done=lambda s: s and self.join(s, "ask"))

    def join(self, ssid, sec):
        def done(problem):
            self.soon()
            if problem: self.shell.notifier.show("Network", "Could not join “%s”" % ssid, problem, "network-wired")
        netman.join(None, ssid, sec, done)


class Battery(Extra):
    key = "battery"

    def __init__(self, shell):
        super().__init__(shell)
        self.present, self.level, self.state, self.left = False, 0, 0, 0
        self.icon(28, self.draw)
        self.proxy = None
        conf.watch(self.size); self.size()
        Gio.DBusProxy.new_for_bus(Gio.BusType.SYSTEM, 0, None, "org.freedesktop.UPower", "/org/freedesktop/UPower/devices/DisplayDevice", "org.freedesktop.UPower.Device", None, self._ready)

    def _ready(self, src, res):
        try: self.proxy = Gio.DBusProxy.new_for_bus_finish(res)
        except GLib.Error: return
        self.proxy.connect("g-properties-changed", lambda *a: self.read())
        self.read()

    def read(self):
        g = lambda n, d: self.proxy.get_cached_property(n).unpack() if self.proxy.get_cached_property(n) else d
        self.present = g("IsPresent", False) and g("Type", 0) == 2
        self.level, self.state = g("Percentage", 0), g("State", 0)
        self.left = g("TimeToEmpty", 0) if self.state == 2 else g("TimeToFull", 0)
        self.update_visible()
        self.area.queue_draw()
        self.shell.battery_changed(self.present, self.level, self.state)

    def wanted(self): return super().wanted() and self.present

    def size(self):
        self.area.set_size_request(28 + (36 if conf.get("menubar", "battery_percent") else 0), 20); self.area.queue_draw()

    def draw(self, cr, w, h):
        r, g, b, _ = cr.get_source().get_rgba()
        if conf.get("menubar", "battery_percent"):
            import gi
            gi.require_version("PangoCairo", "1.0")
            from gi.repository import PangoCairo
            lay = PangoCairo.create_layout(cr); lay.set_font_description(Pango.FontDescription("Lucida Grande,DejaVu Sans 9")); lay.set_text("%d%%" % round(self.level), -1)
            cr.save(); cr.move_to(29, (20 - lay.get_pixel_size()[1]) / 2); PangoCairo.show_layout(cr, lay); cr.restore(); cr.new_path()
        if self.level < 15 and self.state == 2: cr.set_source_rgb(.8, .15, .1)
        step = "%03d" % (20 * int(round(self.level / 20.0)))
        mask_icon(cr, self.area, "battery-%s%s" % (step, "-charging" if self.state == 1 else ""), 2, -1, 22)

    def fill(self):
        t = "%d:%02d" % (self.left // 3600, self.left % 3600 // 60) if self.left else "calculating…"
        self.add("%d%%" % round(self.level))
        self.add({1: t + " until charged", 2: t + " remaining", 4: "Fully charged"}.get(self.state, "On power adapter"))
        self.line()
        self.add("Energy Saver Preferences…", lambda: self.shell.preferences("energy"))


class Calendar(Gtk.MenuItem):
    """This month at a glance."""
    def __init__(self, days=()):
        super().__init__(sensitive=False)
        self.days = days                                             # those with events, as 2026-05-17
        a = Gtk.DrawingArea()
        a.set_size_request(186, 146)
        a.connect("draw", self.draw)
        self.add(a)

    def draw(self, w, cr):
        import calendar
        t = time.localtime()
        cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(11)

        def put(s, col, row, color=INK, bold=False):
            cr.select_font_face("DejaVu Sans", 0, int(bold)); e = cr.text_extents(s)
            cr.set_source_rgb(*color); cr.move_to(13 + col * 26 - e.width / 2 - e.x_bearing, 14 + row * 19); cr.show_text(s)
        first = first_weekday() if conf.get("calendar", "week_start") not in ("0", "5", "6") else int(conf.get("calendar", "week_start"))
        for i in range(7): put(calendar.day_abbr[(first + i) % 7][:2], i, 0, (.45, .45, .5))
        for r, week in enumerate(calendar.Calendar(first).monthdayscalendar(t.tm_year, t.tm_mon)):
            for c, d in enumerate(week):
                if d == t.tm_mday:
                    cr.new_path(); cr.arc(13 + c * 26, 10 + (r + 1) * 19, 9.5, 0, 7); cr.set_source_rgb(*accent_rgb()); cr.fill()
                    put(str(d), c, r + 1, (1, 1, 1), True)
                elif d:
                    put(str(d), c, r + 1)
                    if "%04d-%02d-%02d" % (t.tm_year, t.tm_mon, d) in self.days: cr.new_path(); cr.arc(13 + c * 26, 18 + (r + 1) * 19, 1.6, 0, 7); cr.set_source_rgb(*accent_rgb()); cr.fill()


class Clock(Extra):
    key = "clock"

    def __init__(self, shell):
        super().__init__(shell)
        self.label = Gtk.Label()
        self.item.add(self.label)
        self.label.show()
        self._timer, self.minute = 0, -1
        conf.watch(self.tick)
        self.tick()

    def tick(self):
        if self._timer: GLib.source_remove(self._timer)
        g = lambda k: conf.get("menubar", k)
        now = time.localtime()
        s = time.strftime(("%a " if g("clock_day") else "") + ("%b %-d  " if g("clock_date") else "") + ("%H:%M" if g("clock_24h") else "%I:%M") + (":%S" if g("clock_seconds") else "") + ("" if g("clock_24h") else " %p"), now)
        s = s.replace(" 0", " ") if not g("clock_24h") else s
        self.label.set_text(s.lstrip("0") if not g("clock_24h") else s)
        wait = 1000 - int(time.time() * 1000) % 1000
        if not g("clock_seconds"): wait += (59 - now.tm_sec) * 1000
        self._timer = GLib.timeout_add(wait + 20, self._again)
        if now.tm_min != self.minute: self.minute = now.tm_min; self.shell.agenda.check()

    def _again(self): self._timer = 0; self.tick(); return False

    def fill(self):
        self.add(time.strftime("%A, %e %B %Y").replace("  ", " "))
        a = self.shell.agenda
        self.menu.append(Calendar(a.days)); self.line()
        for w, t in a.today()[:6]:
            if w and not conf.get("menubar", "clock_24h"): w = time.strftime("%-I:%M %p", time.strptime(w, "%H:%M"))
            i = self.add("", lambda: spawn("cheetah-calendar", "--date", time.strftime("%Y-%m-%d"))); i.get_child().set_use_underline(False); s = (w + "  " if w else "") + t; i.get_child().set_text(s if len(s) < 42 else s[:40] + "…")
        if a.days and not a.today(): self.add("Nothing more today")
        self.add("Open Calendar", lambda: spawn("cheetah-calendar")); self.line()
        self.add("Show Seconds", lambda: conf.set("menubar", "clock_seconds", not conf.get("menubar", "clock_seconds")), checked=conf.get("menubar", "clock_seconds"))
        self.add("24-Hour Clock", lambda: conf.set("menubar", "clock_24h", not conf.get("menubar", "clock_24h")), checked=conf.get("menubar", "clock_24h"))
        self.line()
        self.add("Open Clock", lambda: spawn("cheetah-clock"))
        self.add("Date & Time Preferences…", lambda: self.shell.preferences("datetime"))


class Clips(Extra):
    """The last few things that were copied."""
    key = "clipboard"

    def __init__(self, shell): super().__init__(shell); self.icon(20, self.draw)

    def draw(self, cr, w, h):
        cr.set_line_width(1.2)
        cr.rectangle(4.6, 4.6, 10.8, 12.8); cr.stroke(); cr.rectangle(7.5, 2.8, 5, 3.4); cr.fill()
        for y in (9, 11.5, 14): cr.rectangle(7, y, 6, 1)
        cr.fill()

    def fill(self):
        h = self.shell.clipboard
        for e in h.entries[:12]:
            i = self.add("", lambda e=e: h.use(e, self.shell.screen.get_active_window()))
            t = e.title(); l = i.get_child(); l.set_text(t if len(t) < 48 else t[:46] + "…"); l.set_use_underline(False)
        if not h.entries: self.add("Nothing has been copied yet" if h.on else "Clipboard history is off")
        self.line()
        self.add("Show All…", h.open, enabled=bool(h.entries)); self.add("Clear All", h.clear, enabled=bool(h.entries))


class Notices(Extra):
    """The bell: what nobody reacted to, and Do Not Disturb."""
    key = "notifications"
    SHOWN = 10                                                      # the older ones are in a menu of their own

    def __init__(self, shell):
        super().__init__(shell); self.server = shell.notifier; self.icon(20, self.draw)
        self.server.listeners.append(self.area.queue_draw)

    def wanted(self): return super().wanted() or conf.get("notifications", "quiet")      # what is held back must be somewhere

    def draw(self, cr, w, h):
        ink = cr.get_source(); cr.push_group(); cr.set_source(ink)          # so that the stroke through it can cut a gap
        cr.set_line_width(1.2); cr.set_line_join(cairo.LINE_JOIN_ROUND)
        cr.move_to(3.8, 14.4); cr.curve_to(6.4, 12.4, 5.2, 9.6, 6, 7.4); cr.curve_to(6.7, 5.4, 8.2, 4.4, 10, 4.4)
        cr.curve_to(11.8, 4.4, 13.3, 5.4, 14, 7.4); cr.curve_to(14.8, 9.6, 13.6, 12.4, 16.2, 14.4); cr.close_path()
        if self.server.missed and self.server.unseen: cr.fill_preserve()
        cr.stroke()
        cr.arc(10, 3.4, 1, 0, 7); cr.fill(); cr.arc(10, 15.6, 1.9, 0, math.pi); cr.fill()
        if conf.get("notifications", "quiet"):
            for k, op in ((3.8, cairo.OPERATOR_DEST_OUT), (1.3, cairo.OPERATOR_OVER)): cr.set_operator(op); cr.set_line_width(k); cr.move_to(3.5, 3.5); cr.line_to(16.5, 17); cr.stroke()
        cr.pop_group_to_source(); cr.paint()

    @staticmethod
    def ago(t):
        m = int((time.time() - t) / 60)
        if m < 1: return "now"
        if m < 60: return "%d min ago" % m
        s = time.strftime("%H:%M" if conf.get("menubar", "clock_24h") else "%-I:%M %p", time.localtime(t))
        return s if time.localtime(t)[:3] == time.localtime()[:3] else time.strftime("%a ", time.localtime(t)) + s

    def row(self, n):
        from .notify import plain
        esc, cut = GLib.markup_escape_text, lambda s, k: s if len(s) <= k else s[:k - 1] + "…"
        title, body = " ".join((n.title or n.app).split()), " ".join(plain(n.body).split())
        i = Gtk.MenuItem(); l = Gtk.Label(xalign=0, use_markup=True)
        l.set_markup("<b>%s</b>%s\n<small>%s</small>" % (esc(cut(title, 46)), "\n" + esc(cut(body, 52)) if body else "", esc(" · ".join(t for t in (cut(n.app, 30) if title != n.app else "", self.ago(n.when)) if t))))
        i.add(l); i.connect("activate", lambda *a: self.server.open(n))
        if len(body) > 52: i.set_tooltip_text(cut(body, 600))
        return i

    def fill(self):
        on = conf.get("notifications", "quiet"); new = list(self.server.missed)
        self.add("Do Not Disturb", lambda: conf.set("notifications", "quiet", not on), checked=on); self.line()
        for n in new[:self.SHOWN]: self.menu.append(self.row(n))
        if len(new) > self.SHOWN:
            older = Gtk.Menu(); [older.append(self.row(n)) for n in new[self.SHOWN:]]
            i = Gtk.MenuItem(label="%d Earlier" % len(new[self.SHOWN:])); i.set_submenu(older); self.menu.append(i)
        if not new: self.add("No missed notifications")
        self.line()
        self.add("Clear All", self.server.clear, enabled=bool(new))
        self.add("Notification Preferences…", lambda: self.shell.preferences("notifications"))
        GLib.idle_add(lambda: self.server.seen() and False)


class Recording(Extra):
    """A red dot and the time while Grab records the screen. A click stops it."""

    def __init__(self, shell):
        super().__init__(shell)
        self.on, self.began, self.timer = False, 0, 0
        self.item.set_submenu(None); self.item.set_tooltip_text("Stop recording")
        self.icon(50, self.draw)
        self.item.connect("button-press-event", lambda *a: self.stop() or True); self.item.connect("activate", lambda *a: self.stop())
        Gio.bus_watch_name(Gio.BusType.SESSION, "org.cheetah.Recording", Gio.BusNameWatcherFlags.NONE, lambda *a: self.begin(), lambda *a: self.end())

    def wanted(self): return self.on

    def call(self, method, done=None): self.shell.bus.call("org.cheetah.Recording", "/org/cheetah/Recording", "org.cheetah.Recording", method, None, None, 0, 3000, None, done)

    def stop(self): self.call("Stop")

    def begin(self):
        def got(bus, res):
            try: self.began -= bus.call_finish(res).unpack()[0]          # the menu bar may have been started later
            except GLib.Error: pass
        self.on, self.began = True, time.monotonic(); self.call("Seconds", got); self.update_visible()
        if not self.timer: self.timer = GLib.timeout_add(500, lambda: self.area.queue_draw() or True)

    def end(self):
        self.on = False; self.update_visible()
        if self.timer: GLib.source_remove(self.timer); self.timer = 0

    def draw(self, cr, w, h):
        n = max(0, int(time.monotonic() - self.began)); t = "%d:%02d" % (n // 60, n % 60)
        cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(11); cr.move_to(17, 14); cr.show_text(t); cr.new_path()
        cr.arc(9, 10, 4.5, 0, 7); cr.set_source_rgb(.87, .13, .10); cr.fill()


def make(shell): return [c(shell) for c in (Recording, Clips, Notices, Workspaces, Network, Volume, Battery, Clock)]
