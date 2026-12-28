"""Displays, Energy Saver, Keyboard, Mouse and Sound."""
import copy
import os
import re

import cairo

from .. import displays
from ..audio import Audio
from ..ui import accent_rgb, rounded
from .kit import DRY, Gdk, Gio, GLib, Gtk, Pane, Pango, alert, button, conf, hbox, label, output, run_async, scrolled, spawn, system, themed_icon, vbox


class Displays(Pane):
    ident, title, icon = "displays", "Displays", "pref-displays"
    TURNS = (("normal", "Standard"), ("left", "Turned left"), ("right", "Turned right"), ("inverted", "Upside down"))

    def build(self):
        self.outs, self.at, self.drag, self.quiet = [], 0, None, False
        self.map = Gtk.DrawingArea(); self.map.set_size_request(520, 200)
        self.map.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK | Gdk.EventMask.BUTTON1_MOTION_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("motion-notify-event", self.motion), ("button-release-event", self.release)): self.map.connect(s, f)
        self.pack_start(self.map, False, False, 0)
        self.name = label("", "aqua-strong")
        self.res, self.rate, self.turn = Gtk.ComboBoxText(), Gtk.ComboBoxText(), Gtk.ComboBoxText()
        for k, t in self.TURNS: self.turn.append(k, t)
        self.zoom = Gtk.ComboBoxText(); self.hint = label("", "aqua-small")
        self.on, self.main = Gtk.CheckButton(label="Use this display"), Gtk.CheckButton(label="Main display, with the menu bar and Dock")
        self.form()
        self.row("Display:", self.name); self.row("Resolution:", self.res, label("at"), self.rate); self.row("Size of everything:", self.zoom, self.hint); self.row("Rotation:", self.turn); self.row(None, vbox(self.on, self.main, spacing=4))
        self.mirror = Gtk.CheckButton(label="Mirror displays")
        self.res.connect("changed", lambda c: self.change("mode", c.get_active_id())); self.rate.connect("changed", lambda c: self.change("rate", c.get_active_id())); self.turn.connect("changed", lambda c: self.change("rotation", c.get_active_id()))
        self.zoom.connect("changed", lambda c: self.change("zoom", c.get_active_id()))
        self.on.connect("toggled", lambda b: self.change("on", b.get_active())); self.main.connect("toggled", lambda b: b.get_active() and self.change("primary", True)); self.mirror.connect("toggled", lambda b: self.change("mirror", b.get_active()))
        self.every = [self.check("menubar", "every_display", "Menu bar"), self.check("dock", "every_display", "Dock")]
        self.both = hbox(label("On every display:"), *self.every, spacing=12, halign=Gtk.Align.CENTER); self.both.show_all(); self.both.set_no_show_all(True)
        self.bright = None
        d = next(iter(os.listdir("/sys/class/backlight")), None) if os.path.isdir("/sys/class/backlight") else None
        if d: self.row("Brightness:", self.brightness(d))
        hours = [("%02d:%02d" % divmod(m, 60),) * 2 for m in range(0, 24 * 60, 30)]
        self.row("Night Light:", self.radios("nightlight", "mode", (("off", "Off"), ("on", "On"), ("schedule", "By the clock"))))
        self.row(None, label("From"), self.pop("nightlight", "from", hours), label("to"), self.pop("nightlight", "to", hours))
        self.row("Colours:", self.pop("nightlight", "warmth", (("5000", "A little warmer"), ("4000", "Warmer"), ("3000", "Much warmer"))), note="Warmer colours are easier on the eyes in the evening. They do not show in screenshots.")
        self.pack_start(self.both, False, False, 0)
        self.ok = button("Apply", self.apply, default=True); self.back = button("Undo Changes", self.load)
        self.pack_start(hbox(self.mirror, None, button("Detect Displays", self.detect), self.back, self.ok), False, False, 0)
        self.load()

    def brightness(self, d):
        base = "/sys/class/backlight/%s/" % d
        num = lambda n: int(open(base + n).read() or 0)
        s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 1, 100, 1); s.set_draw_value(False); s.set_size_request(230, -1)
        try: s.set_value(num("brightness") * 100 / num("max_brightness"))
        except (OSError, ValueError, ZeroDivisionError): pass

        def put(s):
            v = GLib.Variant("(ssu)", ("backlight", d, max(1, int(num("max_brightness") * s.get_value() / 100))))
            if DRY: return
            try: Gio.bus_get_sync(Gio.BusType.SYSTEM, None).call("org.freedesktop.login1", "/org/freedesktop/login1/session/auto", "org.freedesktop.login1.Session", "SetBrightness", v, None, 0, -1, None, None)
            except GLib.Error: pass
        s.connect("value-changed", put)
        return hbox(s)

    def load(self):
        self.outs = [o for o in displays.read()]
        self.was = copy.deepcopy(self.outs)
        real = self.live()
        self.at = next((n for n, o in enumerate(real) if o.primary), 0)
        self.show_one()

    def live(self): return [o for o in self.outs if o.connected and o.modes]
    def one(self): r = self.live(); return r[min(self.at, len(r) - 1)] if r else None
    def mirrored(self): on = [o for o in self.live() if o.on]; return len(on) > 1 and all((o.x, o.y) == (on[0].x, on[0].y) for o in on)

    def show_one(self):
        o = self.one(); self.quiet = True
        self.res.remove_all(); self.rate.remove_all(); self.zoom.remove_all()
        many = len(self.live()) > 1
        if o:
            self.name.set_text(o.title if o.title == o.name else "%s (%s)" % (o.title, o.name))
            for m in o.modes: self.res.append(m, m.replace("x", " × ") + (" (best)" if m == o.best else ""))
            self.res.set_active_id(o.mode or o.best)
            for r in o.modes.get(o.mode or o.best, []): self.rate.append("%.2f" % r, "%g Hz" % round(r, 1) if r else "Standard")
            self.rate.set_active_id("%.2f" % o.rate) or self.rate.set_active(0)
            best = o.suggested()
            for z in sorted({*displays.SIZES, o.zoom}): self.zoom.append(str(z), "%d%%%s" % (z, " (normal)" if z == 100 else " (suggested)" if z == best else ""))
            self.zoom.set_active_id(str(o.zoom)); self.hint.set_text("" if o.zoom == 100 else "like %d × %d" % o.size())
            self.turn.set_active_id(o.rotation); self.on.set_active(o.on); self.main.set_active(o.primary)
        else: self.name.set_text("No display can be changed here.")
        self.both.set_visible(many)
        for w in (self.res, self.rate, self.zoom, self.turn, self.main): w.set_sensitive(bool(o) and o.on)
        self.on.set_sensitive(many and bool(o) and (not o.on or sum(x.on for x in self.live()) > 1)); self.mirror.set_visible(many); self.mirror.set_no_show_all(not many); self.mirror.set_active(self.mirrored())
        diff = displays.plan(self.outs) != displays.plan(self.was); self.ok.set_sensitive(diff); self.back.set_sensitive(diff)
        self.quiet = False; self.map.queue_draw()

    def change(self, what, v):
        o = self.one()
        if self.quiet or not o or v is None: return
        if what == "rate": o.rate = float(v)
        elif what == "zoom": o.zoom = int(v)
        elif what == "mode": o.mode, o.rate = v, max(o.modes[v])
        elif what == "primary":
            for x in self.outs: x.primary = x is o
        elif what == "mirror": self.set_mirror(v)
        elif what == "on":
            if v: o.on, o.mode, o.rate = True, o.mode or o.best, o.rate or max(o.modes[o.mode or o.best]); o.x, o.y = max([x.x + x.size()[0] for x in self.live() if x.on and x is not o] or [0]), 0
            else:
                o.on = False
                if o.primary: o.primary = False
        else: setattr(o, what, v)
        if what in ("mode", "rotation", "zoom", "on") and not self.mirrored(): self.settle()
        displays.tidy(self.outs); self.show_one()

    def set_mirror(self, v):
        on = self.live()
        if v:
            common = [m for m in on[0].modes if all(m in o.modes for o in on)]
            if not common: alert(self.win, "These displays have no resolution in common."); return
            best = max(common, key=lambda m: [int(x) for x in re.findall(r"\d+", m)[:2]])
            for o in on: o.on, o.mode, o.rate, o.x, o.y, o.rotation, o.zoom = True, best, max(o.modes[best]), 0, 0, "normal", 100
        else:
            x = 0
            for o in on: o.mode, o.rate, o.x, o.y = o.best, max(o.modes[o.best]), x, 0; x += o.size()[0]

    def settle(self, moved=None):
        """Displays must touch and not overlap: push the moved one to the nearest edge of the others."""
        on = [o for o in self.live() if o.on]
        if len(on) < 2: return
        todo = [moved] if moved else on[1:]
        done = [o for o in on if o not in todo]
        for o in todo:
            w, h = o.size(); best = None
            for p in done:
                pw, ph = p.size()
                for x, y in ((p.x + pw, o.y), (p.x - w, o.y), (o.x, p.y + ph), (o.x, p.y - h)):
                    if x in (p.x + pw, p.x - w): y = min(max(y, p.y - h + 40), p.y + ph - 40); y = next((a for a in (p.y, p.y + ph - h) if abs(a - y) < 90), y)
                    else: x = min(max(x, p.x - w + 40), p.x + pw - 40); x = next((a for a in (p.x, p.x + pw - w) if abs(a - x) < 90), x)
                    if any(x < q.x + q.size()[0] and q.x < x + w and y < q.y + q.size()[1] and q.y < y + h for q in done): continue
                    d = abs(x - o.x) + abs(y - o.y)
                    if best is None or d < best[0]: best = d, x, y
            if best: o.x, o.y = best[1:]
            done.append(o)

    # --- the map of displays
    def scale(self):
        rs = [(o.x, o.y) + o.size() for o in self.live() if o.on] or [(0, 0, 1920, 1080)]
        x0, y0, x1, y1 = min(r[0] for r in rs), min(r[1] for r in rs), max(r[0] + r[2] for r in rs), max(r[1] + r[3] for r in rs)
        W, H = self.map.get_allocated_width(), self.map.get_allocated_height()
        k = min((W - 60) / max(1, x1 - x0), (H - 50) / max(1, y1 - y0), .09)
        return k, (W - (x1 - x0) * k) / 2 - x0 * k, (H - (y1 - y0) * k) / 2 - y0 * k

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height()
        cr.set_source_rgb(.72, .75, .80); cr.rectangle(0, 0, W, H); cr.fill(); cr.set_source_rgba(0, 0, 0, .45); cr.set_line_width(1); cr.rectangle(.5, .5, W - 1, H - 1); cr.stroke()
        k, ox, oy = self.view = self.view if self.drag else self.scale(); cur = self.one()
        for o in sorted(self.live(), key=lambda o: o is cur):
            if not o.on: continue
            ww, hh = o.size(); x, y, ww, hh = int(o.x * k + ox), int(o.y * k + oy), int(ww * k), int(hh * k)
            c = accent_rgb(); g = cairo.LinearGradient(0, y, 0, y + hh)
            for s, v in ((0, .55), (1, .2)): g.add_color_stop_rgb(s, *(min(1, a + v) for a in c))
            cr.set_source(g); cr.rectangle(x, y, ww, hh); cr.fill_preserve(); cr.set_source_rgb(*((0, 0, 0) if o is cur else (.35, .4, .5))); cr.set_line_width(2 if o is cur else 1); cr.stroke()
            if o.primary: cr.set_source_rgb(1, 1, 1); cr.rectangle(x + 1, y + 1, ww - 2, max(3, hh * .06)); cr.fill()
            lay = self.create_pango_layout(o.title); lay.set_width((ww - 8) * Pango.SCALE); lay.set_ellipsize(Pango.EllipsizeMode.END); lay.set_alignment(Pango.Alignment.CENTER)
            from gi.repository import PangoCairo
            cr.set_source_rgb(0, 0, 0); cr.move_to(x + 4, y + hh / 2 - 8); PangoCairo.show_layout(cr, lay)

    def hit(self, x, y):
        k, ox, oy = self.scale()
        for n, o in reversed(list(enumerate(self.live()))):
            w, h = o.size()
            if o.on and o.x * k + ox <= x < (o.x + w) * k + ox and o.y * k + oy <= y < (o.y + h) * k + oy: return n

    def press(self, w, e):
        n = self.hit(e.x, e.y)
        off = [i for i, o in enumerate(self.live()) if not o.on]
        if n is None: self.at = off[0] if off and self.one() and self.one().on else self.at; self.show_one(); return
        self.at = n; self.show_one()
        if len([o for o in self.live() if o.on]) > 1 and not self.mirrored(): o = self.one(); self.view = self.scale(); self.drag = e.x, e.y, o.x, o.y

    def motion(self, w, e):
        if not self.drag: return
        x, y, ox, oy = self.drag; k = self.view[0]; o = self.one()
        o.x, o.y = int(ox + (e.x - x) / k), int(oy + (e.y - y) / k); self.map.queue_draw()

    def release(self, w, e):
        if not self.drag: return
        moved = (e.x - self.drag[0]) ** 2 + (e.y - self.drag[1]) ** 2 > 16; o = self.one()
        if moved: self.settle(o); displays.tidy(self.outs)
        else: o.x, o.y = self.drag[2:]
        self.drag = None; self.show_one()

    def detect(self):
        if displays.restore(hotplug=True): GLib.timeout_add(800, lambda: self.load() or False)
        else: self.load()

    def apply(self):
        old, new = copy.deepcopy(self.was), copy.deepcopy(self.outs)

        def done(st, out, err):
            if st:                                        # xrandr stops half way, perhaps with a display switched off
                why = "The graphics driver of this computer cannot show things at another size." if any(o.zoom != 100 for o in new) and "Transform" in err else err or out
                run_async(displays.plan(old), lambda *a: (self.load(), alert(self.win, "The displays could not be changed.", why))); return
            GLib.timeout_add(700, ask)

        def ask():
            left = [15]
            note = label("", "aqua-small", wrap=True, max_width_chars=50)

            def tick():
                note.set_text("The earlier settings come back by themselves in %d seconds." % left[0]); left[0] -= 1
                if left[0] < 0: d.response(1); return False
                return True

            def chosen(b):
                GLib.source_remove(src) if left[0] >= 0 else None
                if b == "Keep": displays.save(new); self.load()
                else: run_async(displays.plan(old), lambda *a: GLib.timeout_add(500, lambda: self.load() or False))
            tick(); src = GLib.timeout_add_seconds(1, tick)
            d = alert(self.win, "Do you want to keep these display settings?", "", ("Revert", "Keep"), chosen, icon="pref-displays", extra=note, default="Keep")
            return False
        run_async(displays.plan(self.outs), done)


class Energy(Pane):
    ident, title, icon = "energy", "Energy Saver", "pref-energy"
    TIMES = [1, 2, 3, 5, 10, 15, 20, 30, 45, 60, 90, 120, 180, 0]

    def build(self):
        bat = any(n.startswith("BAT") for n in (os.listdir("/sys/class/power_supply") if os.path.isdir("/sys/class/power_supply") else ()))
        self.power = label("", "aqua-strong"); self.pack_start(self.power, False, False, 0); self.look(); self.timer = GLib.timeout_add_seconds(20, lambda: self.look() or True)
        self.form()
        self.row("Put the display to sleep after:", self.times("blank"))
        self.line(); self.form()
        self.row("Put the computer to sleep after:" if not bat else "On the power adapter, sleep after:", self.times("sleep_ac"))
        if bat: self.row("On the battery, sleep after:", self.times("sleep_battery"))
        if bat or os.path.exists("/proc/acpi/button/lid"): self.row("When the lid is closed:", self.pop("power", "lid", [("suspend", "Sleep"), ("lock", "Lock the screen"), ("nothing", "Do nothing")]))
        self.row("When the power button is pressed:", self.pop("power", "button", [("ask", "Ask what to do"), ("sleep", "Sleep"), ("shutdown", "Shut down"), ("nothing", "Do nothing")]))
        self.row(None, self.check("power", "lock_on_sleep", "Ask for my password after sleep"))
        self.pack_start(label("Playing movies and programs that ask for it keep the computer awake.", "aqua-small", x=.5), False, False, 0)

    def times(self, key):
        s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, len(self.TIMES) - 1, 1); s.set_draw_value(False); s.set_size_request(230, -1); t = label("", "aqua-small"); t.set_width_chars(12)
        for n in range(len(self.TIMES)): s.add_mark(n, Gtk.PositionType.BOTTOM, None)

        def show(): v = self.TIMES[int(round(s.get_value()))]; t.set_text("Never" if not v else "%d minute%s" % (v, "" if v == 1 else "s") if v < 90 else "%g hours" % (v / 60))

        def f(): v = conf.get("power", key); s.set_value(len(self.TIMES) - 1 if v <= 0 else min(range(len(self.TIMES) - 1), key=lambda n: abs(self.TIMES[n] - v))); show()
        f(); self.syncs.append(lambda: ("power", key) in self.late or f())
        s.connect("value-changed", lambda s: (show(), self.put_soon("power", key, self.TIMES[int(round(s.get_value()))])))
        return hbox(s, t, spacing=8)

    def look(self):
        base, text = "/sys/class/power_supply", "Power adapter"
        for n in sorted(os.listdir(base)) if os.path.isdir(base) else ():
            if n.startswith("BAT"):
                try: text = "Battery: %s%%, %s" % (open("%s/%s/capacity" % (base, n)).read().strip(), open("%s/%s/status" % (base, n)).read().strip().lower())
                except OSError: pass
        self.power.set_text("Power source — " + text)

    def closed(self): GLib.source_remove(self.timer)


def xkb_lists():
    """Layouts, their variants and the options, from the X keyboard rules."""
    lay, var, sect = [], {}, None
    try: text = open("/usr/share/X11/xkb/rules/evdev.lst", encoding="utf-8", errors="replace").read()
    except OSError: return [("us", "English (US)")], {}
    for l in text.splitlines():
        if l.startswith("! "): sect = l[2:].strip(); continue
        p = l.split(None, 1)
        if len(p) < 2: continue
        if sect == "layout" and p[0] != "custom": lay.append((p[0], p[1]))
        elif sect == "variant":
            m = re.match(r"(\S+): (.*)", p[1])
            if m: var.setdefault(m.group(1), []).append((p[0], m.group(2)))
    return sorted(lay, key=lambda x: x[1]), var


class Keyboard(Pane):
    ident, title, icon = "keyboard", "Keyboard", "pref-keyboard"
    CAPS = (("", "Caps Lock"), ("ctrl:nocaps", "Control"), ("caps:super", "Command (Super)"), ("caps:escape", "Escape"), ("compose:caps", "Compose"), ("caps:none", "Nothing"))
    SWAP = (("", "No key"), ("grp:win_space_toggle", "Super-Space"), ("grp:alt_shift_toggle", "Alt-Shift"), ("grp:ctrl_shift_toggle", "Control-Shift"), ("grp:toggle", "Right Alt"))

    def build(self):
        self.form()
        on = self.check("keyboard", "repeat", "Repeat keys that are held down")
        rate, delay = self.slide("keyboard", "repeat_rate", 5, 70, 1, "Slow", "Fast"), self.slide("keyboard", "repeat_delay", 150, 1000, 25, "Short", "Long")
        f = lambda *a: [w.set_sensitive(on.get_active()) for w in (rate, delay)]; f(); on.connect("toggled", f)
        self.row(None, on); self.row("Key repeat rate:", rate); self.row("Delay until repeat:", delay)
        e = Gtk.Entry(placeholder_text="Type here to test the settings", width_chars=34); self.row(None, e)
        self.line()
        self.names, self.variants = xkb_lists(); self.by = dict(self.names)
        self.store = Gtk.ListStore(str, str, str)
        t = self.tree = Gtk.TreeView(model=self.store, headers_visible=False, reorderable=True); t.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(xpad=6), text=2)); s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(290, 86)
        self.rm = button("Remove", self.remove); self.form()
        self.row("Keyboard layouts:", hbox((s,), vbox(button("Add…", self.add_layout), self.rm, spacing=6)), note="The first is used at login. Drag to change the order.")
        self.row("Switch layouts with:", self.option(self.SWAP, "grp:")); self.row("The Caps Lock key acts as:", self.option(self.CAPS, "caps:", "ctrl:nocaps", "compose:caps"))
        self.row(None, self.check("keyboard", "numlock", "Turn on Num Lock at login"))
        self.pack_start(hbox(None, button("Shortcuts…", lambda: self.win.open_pane("shortcuts")), button("Key Caps", lambda: spawn("cheetah-keycaps")), None), False, False, 0)
        self.fill(); self.store.connect("row-deleted", lambda *a: GLib.idle_add(self.keep))

    def fill(self):
        l, v = conf.get("keyboard", "layout"), conf.get("keyboard", "variant")
        if not l:
            q = dict(re.findall(r"(\w+):\s*(\S+)", output("setxkbmap", "-query"))); l, v = q.get("layout", "us"), q.get("variant", "")
        self.filling = True; self.store.clear()
        vs = v.split(",")
        for n, x in enumerate(l.split(",")):
            y = vs[n] if n < len(vs) else ""; self.store.append([x, y, dict(self.variants.get(x, ())).get(y) or self.by.get(x, x)])
        self.filling = False; self.rm.set_sensitive(len(self.store) > 1)

    def keep(self):
        if self.filling or not len(self.store): return False
        conf.set_many("keyboard", dict(layout=",".join(r[0] for r in self.store), variant=",".join(r[1] for r in self.store))); self.rm.set_sensitive(len(self.store) > 1)
        return False

    def remove(self):
        m, it = self.tree.get_selection().get_selected()
        if len(self.store) > 1: self.store.remove(it or self.store[-1].iter)

    def add_layout(self):
        rows = [(a, "", n) for a, n in self.names] + [(a, v, n) for a, vs in self.variants.items() if a in self.by for v, n in vs]
        rows.sort(key=lambda r: r[2])
        st = Gtk.ListStore(str, str, str); [st.append(r) for r in rows]; find = Gtk.SearchEntry(placeholder_text="Language or country"); flt = st.filter_new()
        flt.set_visible_func(lambda m, i, d: all(w in m[i][2].casefold() for w in find.get_text().casefold().split()))
        t = Gtk.TreeView(model=flt, headers_visible=False, enable_search=False); t.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(), text=2)); s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(340, 220)
        find.connect("search-changed", lambda *a: flt.refilter())

        def go(b):
            m, it = t.get_selection().get_selected()
            if b == "Add" and it and len(self.store) < 4: self.store.append(list(m[it])); self.keep()
        d = alert(self.win, "Add a keyboard layout:", "", ("Cancel", "Add"), go, icon="pref-keyboard", extra=vbox(find, s, spacing=8)); t.connect("row-activated", lambda *a: d.response(2)); find.grab_focus()

    def option(self, rows, *mine):
        c = Gtk.ComboBoxText()
        for k, t in rows: c.append(k or "-", t)
        get = lambda: [o for o in conf.get("keyboard", "options").split(",") if o]

        def f(): c.set_active_id(next((o for o in get() if o in dict(rows)), "-"))
        f(); self.syncs.append(f)
        c.connect("changed", lambda c: self.put("keyboard", "options", ",".join([o for o in get() if o not in dict(rows)] + ([c.get_active_id()] if c.get_active_id() != "-" else []))))
        return c


class Mouse(Pane):
    ident, title, icon = "mouse", "Mouse", "pref-mouse"

    def build(self):
        self.form()
        self.row("Tracking speed:", self.slide("mouse", "speed", -1.0, 1.0, .05, "Slow", "Fast", marks=(0,)))
        s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, -900, -150, 25); s.set_draw_value(False); s.set_size_request(230, -1)
        f = lambda: s.set_value(-conf.get("mouse", "double_click")); f(); self.syncs.append(lambda: ("mouse", "double_click") in self.late or f()); s.connect("value-changed", lambda s: self.put_soon("mouse", "double_click", -int(s.get_value())))
        self.row("Double-click speed:", hbox(label("Slow", "aqua-small"), s, label("Fast", "aqua-small"), spacing=6))
        self.lit = False; self.last = 0
        a = Gtk.DrawingArea(); a.set_size_request(230, 54); a.add_events(Gdk.EventMask.BUTTON_PRESS_MASK); a.connect("draw", self.draw); a.connect("button-press-event", self.click); self.row("Test:", a)
        self.line(); self.form()
        self.row("Buttons:", self.radios("mouse", "left_handed", [(False, "Right-handed"), (True, "Left-handed")]))
        self.row("Touchpad:", vbox(self.check("mouse", "tap", "Tap to click"), self.check("mouse", "natural", "Move the contents with my fingers when scrolling"), spacing=4))
        self.row(None, self.check("mouse", "ctrl_click", "In the Finder, Control-click opens the shortcut menu"))
        self.row("Moving windows:", self.pop("windows", "mouse_modifier", [("Super", "Super and drag"), ("Alt", "Alt and drag"), ("None", "Title bar only")]))

    def click(self, w, e):
        if e.button == 1 and e.type == Gdk.EventType.BUTTON_PRESS:
            if e.time - self.last <= conf.get("mouse", "double_click"): self.lit = not self.lit; self.last = 0
            else: self.last = e.time
            w.queue_draw()
        return True

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height()
        rounded(cr, .5, .5, W - 1, H - 1, 5); cr.set_source_rgb(1, 1, 1); cr.fill_preserve(); cr.set_source_rgb(.6, .6, .63); cr.set_line_width(1); cr.stroke()
        im = Gtk.IconTheme.get_default().load_icon("cheetah-finder" if self.lit else "cheetah", 40, Gtk.IconLookupFlags.FORCE_SIZE); Gdk.cairo_set_source_pixbuf(cr, im, 10, 7); cr.paint()
        lay = self.create_pango_layout("Meow!" if self.lit else "Double-click here"); from gi.repository import PangoCairo
        cr.set_source_rgb(.2, .2, .2); cr.move_to(62, H / 2 - 9); PangoCairo.show_layout(cr, lay)


class Sound(Pane):
    ident, title, icon = "sound", "Sound", "pref-sound"

    def build(self):
        self.a = Audio(); self.a.listeners.append(self.heard); self.own = False
        if not self.a.ok: self.pack_start(label("Sound settings need the package pulseaudio-utils.", x=.5), False, False, 20); return
        self.widgets = {}
        for src, title in ((False, "Output"), (True, "Input")):
            dev, vol, mute = Gtk.ComboBoxText(), Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 1), Gtk.CheckButton(label="Mute")
            vol.set_draw_value(False); vol.set_size_request(230, -1); self.widgets[src] = dev, vol, mute
            dev.connect("changed", lambda c, s=src: not self.own and c.get_active_id() and self.a.choose(c.get_active_id(), s)); vol.connect("value-changed", lambda v, s=src: not self.own and self.a.set(int(v.get_value()), s)); mute.connect("toggled", lambda b, s=src: not self.own and self.a.mute(b.get_active(), s))
            self.form(); self.row(title + " device:", dev); self.row(title + " volume:", themed_icon("audio-volume-low-symbolic" if not src else "audio-input-microphone-symbolic", 16), vol, mute); self.line()
        self.form(); self.row("Alerts:", vbox(self.check("sound", "event_sounds", "Play sounds for alerts and actions"), self.check("sound", "volume_feedback", "Play a sound when the volume keys are pressed"), self.check("menubar", "volume", "Show volume in the menu bar"), spacing=4))
        self.pack_start(hbox(None, button("Test the Speakers", self.test), *([button("More…", lambda: spawn("pavucontrol"))] if GLib.find_program_in_path("pavucontrol") else []), None), False, False, 0)
        self.heard()

    def test(self):
        for c in (("canberra-gtk-play", "-i", "audio-volume-change"), ("paplay", "/usr/share/sounds/freedesktop/stereo/complete.oga"), ("speaker-test", "-t", "wav", "-c", "2", "-l", "1")):
            if GLib.find_program_in_path(c[0]): spawn(*c); return

    def heard(self):
        self.own = True; a = self.a
        for src, rows, cur, v, m in ((False, a.sinks, a.default, a.volume, a.muted), (True, a.sources, a.default_source, a.input_volume, a.input_muted)):
            dev, vol, mute = self.widgets[src]
            if [r[0] for r in rows] != [r[1] for r in dev.get_model()]: dev.remove_all(); [dev.append(k, t) for k, t in rows]
            dev.set_active_id(cur); mute.set_active(m)
            if abs(vol.get_value() - v) >= 1: vol.set_value(v)
            for w in (dev, vol, mute): w.set_sensitive(bool(rows))
        self.own = False

    def closed(self): self.a.close()
