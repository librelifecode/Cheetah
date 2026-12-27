"""The Dock: launchers, running programs, minimized windows and the Trash."""
import math
import os
import random

import cairo
import gi
gi.require_version("Wnck", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import PangoCairo, Wnck

from ..ui import Gdk, Gio, GLib, Gtk, Pango, dark, pinstripes, see_through, spawn, x11
from .. import appdb
from ..config import conf
from . import peek

FINDER = "org.cheetah.Finder.desktop"
LAUNCHPAD = "org.cheetah.Launchpad.desktop"
FOOT = 9          # room under the icons for the running mark
LABEL = 30


class Item:
    def __init__(self, kind, key):
        self.kind, self.key = kind, key
        self.name, self.app, self.windows, self.pinned = "", None, [], False
        self.surface, self.badge = None, None
        self.bounce = 0            # start time in microseconds
        self.bounce_until = 0
        self.grow = 1.0            # 0..1 while appearing
        self.grow_to = 1.0         # 0 while dragged off the Dock, so its gap closes
        self.pos = (0, 0)          # centre along the edge, scale
        self.half = 0.0            # half the length of the Dock that belongs to it
        self.slide = 0.0           # drawn this far from pos, easing to 0, when the order changes


class Floating(Gtk.Window):
    """Carries an icon under the pointer: it lifts out of the Dock, fades while letting go
    would remove it, and then either flies back into its place or goes up in smoke."""
    def __init__(self, surface, size, room=0):
        super().__init__(type=Gtk.WindowType.POPUP, app_paintable=True, type_hint=Gdk.WindowTypeHint.DND)
        self.surface, self.size, self.smoke = surface, size, None
        self.room = int(max(size, room)) + 40
        self.scale = self.scale_to = 1.0
        self.alpha, self.alpha_to = 1.0, .8
        self.cx = self.cy = 0
        self.flight, self.anim, self.last = None, 0, 0
        self.set_size_request(self.room, self.room)
        see_through(self, self.draw)
        self.connect("realize", lambda w: w.get_window().input_shape_combine_region(cairo.Region(), 0, 0))

    def at(self, x, y):
        self.cx, self.cy = x, y
        self.move(int(x - self.room / 2), int(y - self.room / 2))

    def lift(self, scale):
        """Start the size of the tile it came from and grow to dragging size."""
        self.scale = scale
        self._go()

    def away(self, on): self.alpha_to = .4 if on else .8; self._go()

    def fly(self, where, done):
        """Glide into the place where() gives as (x, y, size) on the screen, then go."""
        self.flight = dict(where=where, done=done, x=self.cx, y=self.cy, scale=self.scale, alpha=self.alpha, t0=GLib.get_monotonic_time())
        self._go()

    def _go(self):
        if not self.anim and self.smoke is None: self.last = GLib.get_monotonic_time(); self.anim = GLib.timeout_add(15, self._step)

    def _step(self):
        now = GLib.get_monotonic_time()
        dt, self.last = min(.05, (now - self.last) / 1e6), now
        f = self.flight
        if f:
            t = min(1, (now - f["t0"]) / 210000)
            e = 1 - (1 - t) ** 3                                       # fast, then settling
            to = f["where"]() or (f["x"], f["y"], self.size * f["scale"])
            self.at(f["x"] + (to[0] - f["x"]) * e, f["y"] + (to[1] - f["y"]) * e)
            self.scale = f["scale"] + (to[2] / self.size - f["scale"]) * e
            self.alpha = f["alpha"] + (1 - f["alpha"]) * e
            self.queue_draw()
            if t >= 1:
                self.anim = 0; f["done"](); self.destroy()
                return False
            return True
        k, busy = min(1, dt * 16), False
        for name in ("scale", "alpha"):
            v, to = getattr(self, name), getattr(self, name + "_to")
            if abs(to - v) > .005: setattr(self, name, v + (to - v) * k); busy = True
            else: setattr(self, name, to)
        self.queue_draw()
        if not busy: self.anim = 0
        return busy

    def draw(self, w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        c = self.room / 2
        if self.smoke is None:
            paint_icon(cr, self.surface, c, c, self.size * self.scale, self.alpha)
            return
        t = self.smoke
        rnd = random.Random(4)
        for k in range(9):
            a, d = rnd.random() * 6.28, (8 + rnd.random() * 20) * (0.4 + t)
            r = (7 + rnd.random() * 9) * (0.6 + .8 * t)
            x, y = c + math.cos(a) * d, c + math.sin(a) * d
            g = cairo.RadialGradient(x - r * .3, y - r * .3, 0, x, y, r)
            g.add_color_stop_rgba(0, 1, 1, 1, .95 * (1 - t)); g.add_color_stop_rgba(.7, .93, .95, .98, .8 * (1 - t)); g.add_color_stop_rgba(1, .7, .75, .82, 0)
            cr.set_source(g); cr.arc(x, y, r, 0, 7); cr.fill()

    def poof(self):
        if self.anim: GLib.source_remove(self.anim); self.anim = 0
        self.smoke = 0.0

        def step():
            self.smoke += .07
            if self.smoke >= 1: self.destroy(); return False
            self.queue_draw()
            return True
        GLib.timeout_add(22, step)


def surface_size(s):
    sx, sy = s.get_device_scale()
    return s.get_width() / sx, s.get_height() / sy


def paint_icon(cr, surf, cx, cy, size, alpha=1.0):
    if not surf: return
    w, h = surface_size(surf)
    k = size / max(w, h)
    cr.save()
    cr.translate(cx - w * k / 2, cy - h * k / 2); cr.scale(k, k)
    cr.set_source_surface(surf, 0, 0)
    cr.get_source().set_filter(cairo.FILTER_GOOD if k < 1 else cairo.FILTER_BILINEAR)
    cr.paint_with_alpha(alpha)
    cr.restore()


class Dock(Gtk.Window):
    def __init__(self, shell, which=0):
        """which counts the displays, 0 being the main one."""
        super().__init__(title="Dock", type_hint=Gdk.WindowTypeHint.DOCK, decorated=False, app_paintable=True)
        self.shell, self.which, self.used, self.items, self.mon, self.origin = shell, which, True, [], shell.screens()[which], (0, 0)
        self.set_accept_focus(False)
        self.stick()
        self.pointer, self.zoom, self.zoom_to = None, 0.0, 0.0      # pointer: position along the edge
        self.hidden, self.hide_to = 0.0, 0.0
        self.hover, self.pressed, self.drag, self.menu = None, None, None, None
        self.ticking, self._region, self._pin_after = 0, None, 0
        self.peek, self.peek_item, self._rest, self._going = None, None, 0, 0        # the windows shown over an icon
        self.launching = {}
        self.landing = None        # the item whose icon is flying back into place
        self.add_events(Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.LEAVE_NOTIFY_MASK | Gdk.EventMask.ENTER_NOTIFY_MASK | Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        see_through(self, self.draw)
        for s, f in (("motion-notify-event", self.motion), ("enter-notify-event", self.motion), ("leave-notify-event", self.leave), ("button-press-event", self.press), ("button-release-event", self.release)): self.connect(s, f)
        self.drag_dest_set(0, [], 0)
        self.drag_dest_add_uri_targets()
        for s, f in (("drag-motion", self.dnd_motion), ("drag-leave", self.dnd_leave), ("drag-drop", self.dnd_drop), ("drag-data-received", self.dnd_data)): self.connect(s, f)
        for s in ("window-opened", "window-closed", "active-window-changed"): shell.screen.connect(s, lambda *a: self.soon())
        shell.screen.connect("window-opened", lambda s, w: self.track(w))
        for w in shell.screen.get_windows(): self.track(w)
        appdb.db().listeners.append(self.reset)
        Gtk.IconTheme.get_default().connect("changed", lambda *a: self.reset())
        t = os.path.join(GLib.get_user_data_dir(), "Trash", "files")
        os.makedirs(t, mode=0o700, exist_ok=True)
        self.trash = Gio.File.new_for_path(t)
        self.trash_mon = self.trash.monitor_directory(0, None)
        self.trash_mon.connect("changed", lambda *a: self.trash_soon())
        self._rebuild, self._trash = 0, 0
        self.conf_seen = None
        if not which: self.upgrade()
        conf.watch(self.conf_changed)
        self.conf_changed()
        self.show()
        self.place()

    # --- settings and geometry
    def conf_changed(self):
        g = lambda k: conf.get("dock", k)
        seen = (g("position"), g("size"), g("magnify"), g("magnified"), g("autohide"), g("items"), conf.get("appearance", "accent"), g("minimize_into_app"), g("indicators"), pinstripes(), dark())
        if seen == self.conf_seen: return
        self.conf_seen = seen
        self.pos = seen[0] if seen[0] in ("left", "right") else "bottom"
        self.S = max(16, min(128, seen[1]))
        self.M = max(self.S, min(160, seen[3])) if seen[2] else self.S
        self.autohide = seen[4]
        self.hide_to = 1.0 if self.autohide else 0.0
        for i in self.items: i.surface = None
        self.reset()
        self.place()
        self.tick()

    def pinned(self):
        v = [i for i in conf.get("dock", "items").split(";") if i]
        return v or appdb.initial_dock()

    def save_pins(self, ids): conf.set("dock", "items", ";".join(ids))

    def upgrade(self):
        """A Dock kept from before Launchpad existed gets it once, after the Finder; removing it afterwards sticks."""
        if conf.get("dock", "has_launchpad"): return
        v = [i for i in conf.get("dock", "items").split(";") if i]
        if v and LAUNCHPAD not in v:
            v.insert(v.index(FINDER) + 1 if FINDER in v else 0, LAUNCHPAD)
            conf.set_many("dock", {"items": ";".join(v), "has_launchpad": True})
        else: conf.set("dock", "has_launchpad", True)

    def use(self, on):
        if on == self.used: return
        self.used = on
        if on: self.show(); self.place(); self.rebuild()
        else: self.hide()

    def roof(self): return 22 if self.shell.has_bar(self.which) else 0        # the menu bar above it, if this display has one
    def length(self): return self.mon.height - self.roof() if self.pos != "bottom" else self.mon.width
    def across(self): return int(max(self.M, self.S * 1.8) + FOOT + LABEL)
    def thick(self): return self.S + FOOT + 5

    def place(self):
        rs = self.shell.screens()
        if not self.used or self.which >= len(rs): return
        self.mon = m = rs[self.which]
        L, A = self.length(), self.across()
        w, h = (L, A) if self.pos == "bottom" else (A, L)
        x = m.x if self.pos != "right" else m.x + m.width - A
        y = m.y + m.height - A if self.pos == "bottom" else m.y + self.roof()
        g = Gdk.Geometry(); g.min_width, g.min_height, g.max_width, g.max_height = w, h, w, h
        self.set_size_request(w, h); self.set_geometry_hints(None, g, Gdk.WindowHints.MIN_SIZE | Gdk.WindowHints.MAX_SIZE)      # or it keeps its first size as the smallest
        self.resize(w, h); self.move(x, y)
        self.origin = (x, y)
        if self.get_window():
            s, t = Gdk.Screen.get_default(), 0 if self.autohide else self.thick()
            W, H, xid = s.get_width(), s.get_height(), self.get_window().get_xid()
            if self.pos == "bottom": x11.set_strut(xid, W, H, bottom=t and H - (m.y + m.height) + t, start=m.x, end=m.x + m.width - 1)
            elif self.pos == "left": x11.set_strut(xid, W, H, left=t and m.x + t, start=m.y, end=m.y + m.height - 1)
            else: x11.set_strut(xid, W, H, right=t and W - (m.x + m.width) + t, start=m.y, end=m.y + m.height - 1)
        self._region = None
        self.relayout()

    def xy(self, a, depth):
        """Along-the-edge and away-from-the-edge to window coordinates."""
        depth -= self.hidden * (self.across() - LABEL)
        if self.pos == "bottom": return a, self.across() - depth
        return (depth, a) if self.pos == "left" else (self.across() - depth, a)

    def along(self, x, y): return x if self.pos == "bottom" else y
    def depth_of(self, x, y): return self.across() - y if self.pos == "bottom" else x if self.pos == "left" else self.across() - x

    def width_of(self, i): return 14 if i.kind == "sep" else (self.S + 6) * i.grow

    def relayout(self):
        """Work out every icon's centre and scale for the present pointer."""
        ws = [self.width_of(i) for i in self.items]
        fit = min(1.0, (self.length() - 20) / max(1.0, sum(ws)))
        ws = [w * fit for w in ws]
        start = (self.length() - sum(ws)) / 2
        p, reach = self.pointer, self.S * 2.4
        peak = (self.M / self.S - 1) * self.zoom
        # Icons are spaced by the area under the magnification curve, not by its value at
        # each icon, so the Dock's length does not change as the pointer travels along it.
        def area(x):
            d = min(max(x - p, -reach), reach)
            return peak * (d / 2 + reach / (2 * math.pi) * math.sin(math.pi * d / reach))
        if p is None: place = lambda x: x
        else:                                               # the point under the pointer stays put
            still = area(min(max(p, start), start + sum(ws)))
            place = lambda x: x + area(x) - still
        a, first = start, place(start)
        left = first
        for w, i in zip(ws, self.items):
            d = abs(p - (a + w / 2)) if p is not None else reach
            s = 1 + peak * math.cos(d / reach * math.pi / 2) ** 2 if d < reach and i.kind != "sep" else 1.0
            a += w
            right = place(a)
            i.pos, i.half = ((left + right) / 2, s * fit), (right - left) / 2
            left = right
        self.span = (first - 7, left + 7)
        self.update_input()

    def update_input(self):
        if not self.get_window(): return
        a0, a1 = self.span
        deep = self.thick() + (self.M - self.S if self.zoom > .3 else 0)
        if self.hidden > .5: a0, a1, deep = (0, self.length(), 2)
        else: deep = max(1, deep - self.hidden * self.across())
        if self.pos == "bottom": r = (int(a0), int(self.across() - deep), int(a1 - a0), int(deep) + 1)
        elif self.pos == "left": r = (0, int(a0), int(deep), int(a1 - a0))
        else: r = (int(self.across() - deep), int(a0), int(deep) + 1, int(a1 - a0))
        if r != self._region:
            self._region = r
            self.get_window().input_shape_combine_region(cairo.Region(cairo.RectangleInt(*r)), 0, 0)

    # --- contents
    def soon(self):
        if self.used and not self._rebuild: self._rebuild = GLib.idle_add(self._do)

    def _do(self): self._rebuild = 0; self.rebuild(); return False

    def reset(self):
        for i in self.items: i.surface = None
        self.rebuild()

    def track(self, w):
        w.connect("state-changed", lambda w, changed, new: self.window_state(w, changed))
        for s in ("icon-changed", "class-changed"): w.connect(s, lambda *a: self.soon())
        w.connect("name-changed", lambda *a: self.soon() if w.is_minimized() else None)

    def window_state(self, w, changed):
        self.soon()
        if w.or_transient_needs_attention() and not w.is_active(): self.start_bounce(self.shell.key_of(w), 2.0)

    def rebuild(self):
        old = {i.key: i for i in self.items}
        first = not self.items

        def item(kind, key):
            i = old.get(key)
            if not i or i.kind != kind:
                i = Item(kind, key)
                if not first: i.grow = 0.05
            i.windows = []
            return i
        out, seen = [], {}
        docs = []
        for p in self.pinned():
            if "://" in p: docs.append(p); continue
            a = appdb.db().get(p)
            if not a or a.get_id() in seen: continue
            i = item("app", a.get_id())
            i.app, i.name, i.pinned = a, a.get_name(), True
            seen[i.key] = i; out.append(i)
        if FINDER not in seen and appdb.db().get(FINDER):
            i = item("app", FINDER); i.app = appdb.db().get(FINDER); i.name = i.app.get_name(); i.pinned = True
            seen[FINDER] = i; out.insert(0, i)
        minimized = []
        for w in self.shell.windows():
            if w.get_pid() == os.getpid(): continue               # our own dialogs
            key = self.shell.key_of(w)
            if key not in seen:
                i = item("app", key)
                i.app, i.pinned = appdb.db().get(key), False
                i.name = i.app.get_name() if i.app else (w.get_class_group_name() or w.get_name())
                seen[key] = i; out.append(i)
            seen[key].windows.append(w)
            if w.is_minimized() and not x11.get(w.get_xid(), "_CHEETAH_APP_HIDDEN") and not conf.get("dock", "minimize_into_app"): minimized.append((w, key))
        for key in list(self.launching):
            if key in seen and seen[key].windows: self.launching.pop(key); seen[key].bounce_until = 0
        out.append(item("sep", "sep")); out[-1].grow = 1.0
        for u in docs:
            i = item("doc", u); i.name = Gio.File.new_for_uri(u).get_parse_name().rstrip("/").split("/")[-1] or u; i.pinned = True; out.append(i)
        for w, key in minimized:
            i = item("window", w.get_xid())
            i.name, i.windows = w.get_name(), [w]
            if not i.surface: i.surface = self.thumbnail(w); i.badge = seen[key]
            out.append(i)
        t = item("trash", "trash"); t.name, t.grow = "Trash", 1.0
        out.append(t)
        self.items = out
        if self.peek and (self.peek_item not in out or list(self.peek.windows) != self.peek_item.windows): self.close_peek()
        for i in out:
            if not i.surface: self.load_icon(i)
        self.relayout()
        self.publish_geometry()
        self.queue_draw()
        self.tick()

    def trash_soon(self):
        if self._trash: return

        def go():
            self._trash = 0
            for i in self.items:
                if i.kind == "trash": i.surface = None; self.load_icon(i)
            self.queue_draw()
            return False
        self._trash = GLib.timeout_add(250, go)

    def trash_full(self):
        try: return bool(os.listdir(self.trash.get_path()))
        except OSError: return False

    def load_icon(self, i):
        size = int(self.M * 1.0)
        th = Gtk.IconTheme.get_default()
        gic = None
        if i.kind == "trash": gic = Gio.ThemedIcon.new("user-trash-full" if self.trash_full() else "user-trash")
        elif i.kind == "doc":
            try: gic = Gio.File.new_for_uri(i.key).query_info("standard::icon", 0, None).get_icon()
            except GLib.Error: gic = Gio.ThemedIcon.new("text-x-generic")
        elif i.app: gic = i.app.get_icon()
        info = th.lookup_by_gicon_for_scale(gic, size, self.get_scale_factor(), Gtk.IconLookupFlags.FORCE_SIZE) if gic else None
        if not info and i.windows:
            pb = i.windows[0].get_icon()
            if pb and not i.windows[0].get_icon_is_fallback(): i.surface = Gdk.cairo_surface_create_from_pixbuf(pb, 1, None); return
        if not info: info = th.lookup_icon("application-x-executable", size, Gtk.IconLookupFlags.FORCE_SIZE)
        try: i.surface = info.load_surface(None) if info else None
        except GLib.Error: i.surface = None

    def thumbnail(self, w):
        v = x11.get(w.get_xid(), "_CHEETAH_THUMBNAIL")
        if v and len(v) > 2 and len(v) >= 2 + v[0] * v[1]:
            import array
            s = cairo.ImageSurface(cairo.FORMAT_ARGB32, v[0], v[1])
            d = array.array("I", v[2:2 + v[0] * v[1]])
            s.get_data()[:] = d.tobytes()
            s.mark_dirty()
            return s
        pb = w.get_icon()
        return Gdk.cairo_surface_create_from_pixbuf(pb, 1, None) if pb else None

    def publish_geometry(self):
        """Tell the window manager where minimized windows should pour to."""
        ox, oy = self.origin
        slot = next((i for i in self.items if i.kind == "trash"), None)
        for i in self.items:
            ws = i.windows if i.kind in ("app", "window") else []
            for w in ws:
                if self.shell.dock_for(w) is not self: continue
                into = conf.get("dock", "minimize_into_app")
                if w.is_minimized() and i.kind == "app" and not into: continue
                a = i.pos[0] if i.kind == "window" or into else slot.pos[0] - self.S * .5
                x, y = self.xy(a, FOOT + self.S / 2 + self.hidden * self.across())
                w.set_icon_geometry(int(ox + x - self.S / 2), int(oy + y - self.S / 2), self.S, self.S)

    # --- animation
    def tick(self):
        if not self.ticking and self.get_realized(): self.ticking = self.add_tick_callback(self._tick); self.last = 0

    def _tick(self, w, clock):
        now = clock.get_frame_time()
        dt = min(.05, (now - self.last) / 1e6) if self.last else .016
        self.last = now
        busy = False
        ease = lambda v, to, rate: (to, False) if abs(to - v) < .01 else (v + (to - v) * min(1, dt * rate), True)
        self.zoom, b = ease(self.zoom, self.zoom_to if self.M > self.S else 0, 18); busy |= b
        self.hidden, b = ease(self.hidden, self.hide_to, 12); busy |= b
        if self.zoom == 0 and self.zoom_to == 0 and not self.menu: self.pointer = None
        for i in self.items:
            if i.grow != i.grow_to:
                i.grow = min(i.grow_to, i.grow + dt * 5) if i.grow < i.grow_to else max(i.grow_to, i.grow - dt * 7)
                busy = True
            if i.slide:
                i.slide *= math.exp(-dt * 15)
                if abs(i.slide) < .3: i.slide = 0.0
                busy = True
            if i.bounce:
                i.bounce_until = i.bounce_until or now                    # 0: stop, but land first
                if now >= i.bounce + math.ceil((i.bounce_until - i.bounce) / 600000) * 600000: i.bounce = 0
                else: busy = True
        self.relayout()
        self.queue_draw()
        if not busy:
            self.ticking = 0
            self.publish_geometry()
            return False
        return True

    def start_bounce(self, key, seconds=10):
        if not conf.get("dock", "bounce"): return
        for i in self.items:
            if i.key == key:
                now = GLib.get_monotonic_time()
                if not i.bounce: i.bounce = now
                i.bounce_until = now + int(seconds * 1e6)
                self.tick()

    # --- drawing
    def draw(self, w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        if self.hidden > .98: return True
        a0, a1 = self.span
        x0, y0 = self.xy(a0, self.thick()); x1, y1 = self.xy(a1, -2)
        x, y, W, H = min(x0, x1), min(y0, y1), abs(x1 - x0), abs(y1 - y0)
        stripes, night = self.conf_seen[-2:] if self.conf_seen else (pinstripes(), dark())
        cr.rectangle(x, y, W, H); cr.set_source_rgba(*((.12, .125, .14, .72) if night else (.96, .97, .99, .52))); cr.fill()
        cr.save(); cr.rectangle(x, y, W, H); cr.clip()                    # pinstripes
        cr.set_source_rgba(1, 1, 1, .045 if night else .30)
        k = math.floor(y)
        while stripes and k < y + H: cr.rectangle(x, k, W, 2); k += 4
        cr.fill(); cr.restore()
        cr.set_line_width(1); cr.set_source_rgba(1, 1, 1, .16 if night else .75); cr.rectangle(x + .5, y + .5, W - 1, H + 2 if self.pos == "bottom" else H - 1); cr.stroke()
        cr.set_source_rgba(0, 0, 0, .6 if night else .22); cr.rectangle(x - .5, y - .5, W + 1, H + 4 if self.pos == "bottom" else H + 1); cr.stroke()
        now = GLib.get_monotonic_time()
        for i in self.items:
            if (self.drag and self.drag["item"] is i) or self.landing is i: continue
            a, s = i.pos
            a += i.slide
            if i.kind == "sep":
                for d in range(5, int(self.thick()) - 4, 4):
                    px, py = self.xy(a, d); cr.rectangle(int(px) - 1, int(py) - 1, 2, 2)
                cr.set_source_rgba(*((.85, .87, .92, .4) if night else (.15, .18, .25, .45))); cr.fill()
                continue
            size = self.S * s * min(1, i.grow)
            d = FOOT + size / 2
            if i.bounce: d += abs(math.sin((now - i.bounce) / 600000.0 * math.pi)) * self.S * .62
            cx, cy = self.xy(a, d)
            down = self.pressed and self.pressed[0] is i and self.hover is i
            paint_icon(cr, i.surface, cx, cy, size)
            if down and i.surface:                                       # darken while pressed
                cr.push_group(); paint_icon(cr, i.surface, cx, cy, size); mask = cr.pop_group()
                cr.set_source_rgba(0, 0, 0, .4); cr.mask(mask)
            if i.kind == "window" and i.badge and i.badge.surface: paint_icon(cr, i.badge.surface, cx + size * .32, cy + size * .30, size * .42)
            if i.kind == "app" and (i.windows or i.key == FINDER) and conf.get("dock", "indicators"): self.running_mark(cr, a, len(i.windows))
        if self.hover and self.hover.kind != "sep" and not self.menu and not self.peek and self.zoom_to: self.draw_label(cr, self.hover)
        return True

    def running_mark(self, cr, a, windows=1):
        """A small triangle for each window, up to four; a plus says there are more."""
        n = max(1, min(4, windows))
        half, step = (4.5, 0) if n == 1 else (3.0, 7.5)
        start = a - step * (n - 1) / 2
        for k in range(n):
            at = start + k * step
            pts = [self.xy(at - half, 1), self.xy(at + half, 1), self.xy(at, 6.5 if n == 1 else 5.5)]
            cr.move_to(*pts[0]); cr.line_to(*pts[1]); cr.line_to(*pts[2]); cr.close_path()
        if windows > 4:
            at = start + n * step
            for p, q in (((at - 2.5, 3.5), (at + 2.5, 3.5)), ((at, 1), (at, 6))):
                x0, y0 = self.xy(*p); x1, y1 = self.xy(*q)
                cr.rectangle(min(x0, x1) - (.6 if x0 == x1 else 0), min(y0, y1) - (.6 if y0 == y1 else 0), abs(x1 - x0) or 1.2, abs(y1 - y0) or 1.2)
        cr.set_source_rgba(*((.92, .93, .97, .9) if self.conf_seen and self.conf_seen[-1] else (.05, .06, .1, .9))); cr.fill()

    def draw_label(self, cr, i):
        l = self.create_pango_layout(i.name)
        fd = Pango.FontDescription.from_string(conf.get("appearance", "font")); fd.set_weight(Pango.Weight.BOLD); fd.set_size(int(fd.get_size() * 1.15))
        l.set_font_description(fd); l.set_ellipsize(Pango.EllipsizeMode.MIDDLE); l.set_width(320 * Pango.SCALE)
        w, h = l.get_pixel_size()
        a, s = i.pos
        x, y = self.xy(a, FOOT + self.S * s + 6)
        if self.pos == "bottom": x, y = x - w / 2, y - h
        elif self.pos == "left": y -= h / 2
        else: x, y = x - w, y - h / 2
        x = max(4, min(x, self.get_allocated_width() - w - 4))
        y = max(1, y)
        cr.set_source_rgba(0, 0, 0, .22)
        for dx, dy in ((-1, 1), (1, 1), (0, 2), (0, 0), (-1, 0), (1, 0), (0, 3), (-1, 2), (1, 2)): cr.move_to(x + dx, y + dy); PangoCairo.show_layout(cr, l)
        cr.set_source_rgb(1, 1, 1); cr.move_to(x, y); PangoCairo.show_layout(cr, l)

    # --- pointer
    def at(self, a):
        for i in self.items:
            c = i.pos[0]
            if abs(a - c) <= i.half + .5: return i

    def motion(self, w, e):
        a = self.along(e.x, e.y)
        self.hide_to = 0.0
        if self.pressed and not self.drag and self.pressed[0].kind not in ("trash", "window", "sep"):
            i, x, y = self.pressed
            if math.hypot(e.x - x, e.y - y) > 9: self.begin_drag(i)
        if self.drag:
            gx, gy = self.drag["grip"]
            self.drag["win"].at(e.x_root + gx, e.y_root + gy)
            away = self.depth_of(e.x, e.y) > self.across() * 1.05 and self.drag["item"].key != FINDER
            if away != self.drag["away"]:
                self.drag["away"] = away
                self.drag["win"].away(away)
                self.drag["item"].grow_to = 0.0 if away else 1.0       # its gap closes while it would be removed
                self.tick()
            if not away: self.reorder(self.along(e.x + gx, e.y + gy))
            return True
        self.pointer = a
        self.zoom_to = 1.0
        over = self.at(a)
        if over is not self.hover: self.rest_on(over)
        self.hover = over
        self.relayout()
        self.tick()
        self.queue_draw()
        return True

    def leave(self, w, e):
        if self.menu or self.drag or e.mode != Gdk.CrossingMode.NORMAL: return
        self.zoom_to, self.hover = 0.0, None
        self.unrest(); self.peek_leaving()
        if self.autohide: GLib.timeout_add(350, self._maybe_hide)
        self.tick()
        self.queue_draw()

    def _maybe_hide(self):
        if self.autohide and self.zoom_to == 0 and not self.menu and not self.peek: self.hide_to = 1.0; self.tick()
        return False

    def press(self, w, e):
        if e.type != Gdk.EventType.BUTTON_PRESS: return True
        self.unrest(); self.close_peek()
        i = self.at(self.along(e.x, e.y))
        if not i: return True
        if e.button == 3 or (e.button == 1 and i.kind != "app" and e.state & Gdk.ModifierType.CONTROL_MASK): self.popup(i, e); return True
        if e.button == 1:
            self.pressed = (i, e.x, e.y)
            if i.kind == "app":                                          # click and hold also opens the menu
                self._hold = GLib.timeout_add(700, self._held, i, e.copy())
            self.queue_draw()
        elif e.button == 2 and i.kind == "app" and i.app: self.another(i)
        return True

    def _held(self, i, e):
        self._hold = 0
        if self.pressed and self.pressed[0] is i and not self.drag: self.pressed = None; self.popup(i, e)
        return False

    def release(self, w, e):
        if getattr(self, "_hold", 0): GLib.source_remove(self._hold); self._hold = 0
        if self.drag: self.end_drag(e); return True
        p, self.pressed = self.pressed, None
        if e.button == 1 and p and self.at(self.along(e.x, e.y)) is p[0]: self.click(p[0], e)
        self.queue_draw()
        return True

    def click(self, i, e):
        t = e.time
        if i.kind == "trash": self.shell.open_folder("trash:///")
        elif i.kind == "doc": self.shell.open_uri(i.key)
        elif i.kind == "window": i.windows[0].activate(t)
        elif i.kind == "app":
            if e.state & Gdk.ModifierType.MOD1_MASK and i.windows: self.shell.hide_app(i.windows[0]); return
            if e.state & Gdk.ModifierType.CONTROL_MASK and i.app: self.another(i); return
            self.activate(i, t)

    def another(self, i):
        """A new window, whether the program has one or not."""
        if i.windows and i.key != LAUNCHPAD: appdb.new_window(i.app)
        else: self.launch(i)

    def activate(self, i, t):
        ws = i.windows
        if not ws: self.launch(i); return
        if any(x11.get(w.get_xid(), "_CHEETAH_APP_HIDDEN") for w in ws): x11.message(ws[0].get_xid(), "_CHEETAH_HIDE_APP", 0)
        here = [w for w in ws if not w.is_minimized()]
        if not here: ws[-1].activate(t); return
        order = [w for w in self.shell.screen.get_windows_stacked() if w in here]
        for w in order[:-1]: x11.message(w.get_xid(), "_NET_RESTACK_WINDOW", 2, 0, 0)
        order[-1].activate(t)

    def launch(self, i):
        if i.key == LAUNCHPAD: self.shell.launchpad(); return
        if i.app and appdb.launch(i.app):
            self.launching[i.key] = True
            self.start_bounce(i.key, 10)
            GLib.timeout_add_seconds(11, lambda k=i.key: self.launching.pop(k, None) and False)

    # --- the windows of a program, after the pointer has rested on its icon
    def rest_on(self, i):
        """Start counting; with the windows of one already showing, go over to the next at once."""
        self.unrest()
        if self.peek and self.peek_item is i: self.peek_staying(); return
        quick = self.peek is not None
        if i and i.kind == "app" and i.windows and not self.drag and not self.menu:
            self._rest = GLib.timeout_add(150 if quick else 1200, self.open_peek, i.key)
        elif quick: self.peek_leaving()

    def unrest(self):
        if self._rest: GLib.source_remove(self._rest); self._rest = 0

    def open_peek(self, key):
        self._rest = 0
        i = next((k for k in self.items if k.key == key and k.kind == "app"), None)
        if not i or not i.windows or self.hover is not i or self.drag or self.menu or self.pressed: return False
        peek.ask(i.windows)
        self._rest = GLib.timeout_add(90, self.show_peek, key)           # the pictures take a moment
        return False

    def show_peek(self, key):
        self._rest = 0
        i = next((k for k in self.items if k.key == key and k.kind == "app"), None)
        if not i or not i.windows or self.drag or self.menu or not self.get_window(): return False
        self.close_peek()
        p = self.peek = peek.Peek(i.windows, self.thumbnail, self.peek_chose, self.peek_staying, self.peek_leaving, self.mon.width - 40)
        self.peek_item = i
        a, s = i.pos
        x, y = self.screen(a, FOOT + self.M + 8)                        # clear of the icon at its largest
        m, roof = self.mon, self.roof()
        if self.pos == "bottom": x, y = x - p.w / 2, y - p.h
        elif self.pos == "left": y -= p.h / 2
        else: x, y = x - p.w, y - p.h / 2
        p.move(int(max(m.x + 4, min(x, m.x + m.width - p.w - 4))), int(max(m.y + roof + 4, min(y, m.y + m.height - p.h - 4))))
        p.show_all()
        self.queue_draw()
        return False

    def peek_chose(self, w):
        self.close_peek()
        t = Gtk.get_current_event_time()
        if x11.get(w.get_xid(), "_CHEETAH_APP_HIDDEN"): x11.message(w.get_xid(), "_CHEETAH_HIDE_APP", 0)
        w.activate(t)

    def peek_staying(self):
        if self._going: GLib.source_remove(self._going); self._going = 0

    def peek_leaving(self):
        """A moment's grace, for the way from the icon to the pictures."""
        self.peek_staying()
        if self.peek: self._going = GLib.timeout_add(400, self.peek_gone)

    def peek_gone(self):
        self._going = 0; self.close_peek()
        if self.autohide: GLib.timeout_add(100, self._maybe_hide)
        return False

    def close_peek(self):
        self.peek_staying()
        if self.peek: self.peek.destroy(); self.peek = self.peek_item = None; self.queue_draw()

    # --- rearranging
    def screen(self, a, depth):
        x, y = self.xy(a, depth)
        _, ox, oy = self.get_window().get_origin()
        return ox + x, oy + y

    def slot(self, i):
        """Where item i's icon is drawn, on the screen: x, y, size."""
        if i not in self.items: return None
        a, s = i.pos
        size = self.S * s * min(1, i.grow)
        x, y = self.screen(a + i.slide, FOOT + size / 2)
        return x, y, size

    def begin_drag(self, i):
        size = int(self.S * 1.15)
        win = Floating(i.surface, size, self.M)
        _, px, py = self.pressed
        cx, cy = self.xy(i.pos[0] + i.slide, FOOT + self.S * i.pos[1] / 2)
        self.drag = {"item": i, "win": win, "away": False, "grip": (cx - px, cy - py)}   # it stays where it was held
        _, x, y = Gdk.Display.get_default().get_default_seat().get_pointer().get_position()
        win.at(x + cx - px, y + cy - py)
        win.lift(self.S * i.pos[1] / size)
        win.show_all()
        self.zoom_to = 0.0                               # magnification settles while the icons are moved
        self.tick()

    def reorder(self, a):
        i = self.drag["item"]
        was = {id(k): k.pos[0] + k.slide for k in self.items}
        at = self.items.index(i)
        self.items.remove(i)
        lo = next((n for n, k in enumerate(self.items) if k.kind == i.kind), None)
        if i.kind == "doc": lo = next(n for n, k in enumerate(self.items) if k.kind == "sep") + 1
        hi = (lo or 0) + sum(1 for k in self.items if k.kind == i.kind)
        n = lo or 0
        while n < hi and self.items[n].pos[0] < a: n += 1
        self.items.insert(n, i)
        if n == at: return
        self.relayout()
        for k in self.items:                             # the others glide from where they were
            if k is not i: k.slide = was[id(k)] - k.pos[0]
        self.tick()

    def end_drag(self, e):
        i, win, away = self.drag["item"], self.drag["win"], self.drag["away"]
        if i.key == FINDER: away = False                 # the Finder can move, but it always stays in the Dock
        self.drag = self.pressed = None
        pins = [k.key for k in self.items if k.kind in ("app", "doc") and (k.pinned or k is i)]
        i.grow_to = 1.0
        if away:
            pins = [k for k in pins if k != i.key]
            win.poof()
        else:
            self.landing = i

            def landed():
                if self.landing is i: self.landing = None
                self.queue_draw()
            win.fly(lambda: self.slot(i), landed)
        i.pinned = not away
        self.save_pins(pins)
        inside = 0 <= e.x < self.get_allocated_width() and 0 <= e.y < self.get_allocated_height()
        self.zoom_to = 1.0 if inside and not away else 0.0
        if inside: self.pointer = self.along(e.x, e.y)
        else: self.hover = None                          # the pointer left while the drag held it
        self.rebuild()

    # --- drops from elsewhere
    def dnd_motion(self, w, ctx, x, y, t):
        self.unrest(); self.close_peek()
        self.pointer, self.zoom_to, self.hide_to = self.along(x, y), 1.0, 0.0
        self.hover = self.at(self.pointer)
        self.relayout(); self.tick()
        Gdk.drag_status(ctx, Gdk.DragAction.COPY if ctx.get_actions() & Gdk.DragAction.COPY else ctx.get_suggested_action(), t)
        return True

    def dnd_leave(self, *a): self.zoom_to, self.hover = 0.0, None; self.tick()

    def dnd_drop(self, w, ctx, x, y, t):
        target = self.drag_dest_find_target(ctx, None)
        if not target: return False
        self.drop_at = self.along(x, y)
        self.drag_get_data(ctx, target, t)
        return True

    def dnd_data(self, w, ctx, x, y, data, info, t):
        uris = data.get_uris() or []
        Gtk.drag_finish(ctx, bool(uris), False, t)
        if not uris: return
        a, i = self.drop_at, self.at(self.drop_at)
        sep = next(k for k in self.items if k.kind == "sep").pos[0]
        if i and i.kind == "trash": self.shell.trash(uris); return
        pins = [k.key for k in self.items if k.pinned]
        apps = [u for u in uris if u.endswith(".desktop")]
        if apps:
            n = sum(1 for k in self.items if k.pinned and k.kind == "app" and k.pos[0] < a)
            for u in apps:
                ident = u.split("/")[-1]
                if appdb.db().get(ident) and ident not in pins: pins.insert(max(1, n), ident)
            self.save_pins(pins); self.rebuild()
        elif i and i.kind == "app" and i.app and a < sep:
            appdb.launch(i.app, uris=uris)
            if not i.windows: self.launching[i.key] = True; self.start_bounce(i.key, 6)
        else:
            self.save_pins(pins + [u for u in uris if u not in pins]); self.rebuild()

    # --- menus
    def popup(self, i, e):
        m = Gtk.Menu()

        def add(text, fn, checked=None):
            it = Gtk.CheckMenuItem(label=text, active=checked) if checked is not None else Gtk.MenuItem(label=text)
            it.connect("activate", lambda *a: fn())
            m.append(it)
        line = lambda: m.append(Gtk.SeparatorMenuItem())
        t = e.time
        if i.kind == "app":
            for w in i.windows: add(w.get_name()[:60], lambda w=w: w.activate(Gtk.get_current_event_time() or t), checked=w.is_active())
            if i.windows: line()
            if i.app:
                for act in i.app.list_actions(): add(i.app.get_action_name(act), lambda act=act: i.app.launch_action(act, None))
                if i.app.list_actions(): line()
            if i.app and i.key != FINDER:
                add("Keep in Dock", lambda: self.pin(i, not i.pinned), checked=i.pinned)
                path = i.app.get_filename()
                if path: add("Show in Finder", lambda: self.shell.reveal(path))
                line()
            if i.windows:
                add("Hide", lambda: self.shell.hide_app(i.windows[0]))
                add("Quit", lambda: self.shell.quit_app(i.windows))
            else: add("Open", lambda: self.launch(i))
        elif i.kind == "window":
            add("Open", lambda: i.windows[0].activate(Gtk.get_current_event_time() or t)); add("Close", lambda: i.windows[0].close(Gtk.get_current_event_time() or t))
        elif i.kind == "doc":
            add("Open", lambda: self.shell.open_uri(i.key)); add("Remove from Dock", lambda: self.pin(i, False))
        elif i.kind == "trash":
            add("Open", lambda: self.shell.open_folder("trash:///"))
            if self.trash_full(): add("Empty Trash…", self.shell.empty_trash)
        else:
            tog = lambda k: conf.set("dock", k, not conf.get("dock", k))
            add("Magnification", lambda: tog("magnify"), checked=conf.get("dock", "magnify")); add("Hide Automatically", lambda: tog("autohide"), checked=conf.get("dock", "autohide"))
            line()
            for p in ("left", "bottom", "right"): add("Position on " + p.title(), lambda p=p: conf.set("dock", "position", p), checked=self.pos == p)
            line(); add("Dock Preferences…", lambda: self.shell.preferences("dock"))
        m.show_all()
        m.attach_to_widget(self, None)
        self.menu = m
        m.connect("deactivate", self._menu_done)
        a, s = i.pos
        x, y = self.xy(a, FOOT + self.S * s + 4)
        r = Gdk.Rectangle(); r.x, r.y, r.width, r.height = int(x), int(y), 1, 1
        G = Gdk.Gravity
        an, me = {"bottom": (G.NORTH, G.SOUTH), "left": (G.EAST, G.WEST), "right": (G.WEST, G.EAST)}[self.pos]
        m.popup_at_rect(self.get_window(), r, an, me, e)
        self.queue_draw()

    def _menu_done(self, m):
        self.menu, self.pressed = None, None
        self.zoom_to, self.hover = 0.0, None
        if self.autohide: GLib.timeout_add(350, self._maybe_hide)
        self.tick()

    def pin(self, i, on):
        pins = [k.key for k in self.items if k.pinned]
        if on and i.key not in pins: pins.append(i.key)
        elif not on: pins = [k for k in pins if k != i.key]
        self.save_pins(pins); self.rebuild()
