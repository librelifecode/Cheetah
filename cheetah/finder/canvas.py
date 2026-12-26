"""The icon view, used for windows (a scrolling grid) and for the desktop
(icons stay where you put them)."""
import math
import time

import cairo
from gi.repository import GObject

from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, Pango, accent_rgb, ink, rounded, scrolled
from . import images
from .ops import split_ext

TARGETS = [Gtk.TargetEntry.new("text/uri-list", 0, 0)]
ACTIONS = Gdk.DragAction.COPY | Gdk.DragAction.MOVE | Gdk.DragAction.LINK
DRAG = {}                                                          # what is being dragged when it started in this process
PAD = 12


def ask(self, owner, name):
    """Views pass questions they cannot answer on to whoever holds them."""
    o = self.__dict__.get(owner)
    if o is None or name.startswith(("_", "do_")): raise AttributeError(name)
    return getattr(o, name)


def drop_action(ctx, dest_fs, t):
    """Move on the same disk, copy between disks, unless a modifier key says otherwise."""
    a = ctx.get_actions()
    if bin(int(a) & int(ACTIONS)).count("1") == 1: return ctx.get_suggested_action()
    if DRAG and Gtk.drag_get_source_widget(ctx) is not None:
        if DRAG.get("virtual"): return Gdk.DragAction.LINK if a & Gdk.DragAction.LINK else Gdk.DragAction.COPY
        same = dest_fs is None or all(f in (None, dest_fs) for f in DRAG.get("fs", ()))
        return Gdk.DragAction.MOVE if same and a & Gdk.DragAction.MOVE else Gdk.DragAction.COPY
    return Gdk.DragAction.COPY if a & Gdk.DragAction.COPY else ctx.get_suggested_action()


def drag_picture(widget, spots, scale):
    """A translucent image of what is dragged. spots: [(surface, layout, dx, dy)] around the pointer."""
    spots = spots[:60]
    x0, y0 = min(s[2] for s in spots) - 60, min(s[3] for s in spots) - 4
    x1, y1 = max(s[2] for s in spots) + 180, max(s[3] for s in spots) + 180
    x0, y0, x1, y1 = max(x0, -500), max(y0, -400), min(x1, 500), min(y1, 400)
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, int((x1 - x0) * scale), int((y1 - y0) * scale))
    s.set_device_scale(scale, scale)
    cr = cairo.Context(s)
    from gi.repository import PangoCairo
    for surf, lay, dx, dy, lx, ly in [(a[0], a[1], a[2] - x0, a[3] - y0, a[4] - x0, a[5] - y0) for a in spots]:
        cr.set_source_surface(surf, dx, dy); cr.paint_with_alpha(.6)
        if lay: cr.set_source_rgba(0, 0, 0, .75); cr.move_to(lx, ly); PangoCairo.show_layout(cr, lay)
    s.set_device_offset(x0 * scale, y0 * scale)
    return s


def on_grid(wanted, cols, rows, cw, ch, top=8):
    """The desktop's grid. wanted is {name: (from the right, from the top)}; the answer has the free cell nearest to each,
    in the same terms. What is in a cell already stays in it, whatever else would like to be there."""
    cells = {((c + 1) * cw, top + r * ch) for c in range(cols) for r in range(rows)}
    out = {}

    def far(want, cell): return (want[0] - cell[0]) ** 2 + (want[1] - cell[1]) ** 2
    for k, want in wanted.items():
        if want in cells: out[k] = want; cells.discard(want)
    for k, want in wanted.items():
        if k not in out:
            out[k] = min(cells, key=lambda c: (far(want, c), c)) if cells else want
            cells.discard(out[k])
    return out


class Canvas(Gtk.DrawingArea, Gtk.Scrollable):
    __gtype_name__ = "CheetahFinderCanvas"
    hadjustment = GObject.Property(type=Gtk.Adjustment)
    vadjustment = GObject.Property(type=Gtk.Adjustment)
    hscroll_policy = GObject.Property(type=Gtk.ScrollablePolicy, default=Gtk.ScrollablePolicy.MINIMUM)
    vscroll_policy = GObject.Property(type=Gtk.ScrollablePolicy, default=Gtk.ScrollablePolicy.MINIMUM)

    def __init__(self, host, free=False):
        super().__init__(can_focus=True)
        self.host, self.free = host, free
        self.items, self.pos, self.sel = [], {}, set()
        self.index = {}
        self.cursor = None
        self.size, self.cw, self.ch, self.cols = 48, 100, 100, 1
        self.band = self.pressed = self.over = None
        self.typed, self.typed_at, self.slow, self.edge = "", 0, 0, 0
        self.fixed = {}                                             # desktop: uri -> (from the right, from the top)
        self.area = (0, 0, 800, 600)                                # desktop: where icons go
        self.grid = False                                           # desktop: only in rows and columns
        self.content_h = 0
        M = Gdk.EventMask
        self.add_events(M.BUTTON_PRESS_MASK | M.BUTTON_RELEASE_MASK | M.POINTER_MOTION_MASK | M.KEY_PRESS_MASK | M.FOCUS_CHANGE_MASK | M.SCROLL_MASK | M.SMOOTH_SCROLL_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("button-release-event", self.release), ("motion-notify-event", self.motion), ("key-press-event", self.key),
                     ("size-allocate", lambda *a: self.relayout()), ("drag-begin", self.drag_begin_), ("drag-data-get", self.drag_get), ("drag-end", self.drag_end),
                     ("drag-motion", self.drag_motion_), ("drag-leave", self.drag_leave_), ("drag-drop", self.drag_drop_), ("drag-data-received", self.drag_received),
                     ("focus-in-event", lambda *a: self.queue_draw()), ("focus-out-event", lambda *a: self.queue_draw()), ("style-updated", lambda *a: self.forget_text())):
            self.connect(s, f)
        self.connect("notify::vadjustment", self._adj)
        self.drag_dest_set(0, TARGETS, ACTIONS)

    def _adj(self, *a):
        v = self.props.vadjustment
        if v: v.connect("value-changed", lambda *x: self.queue_draw()); self.relayout()

    def do_get_border(self): return False, Gtk.Border()
    def do_get_preferred_width(self): return 60, 300
    def do_get_preferred_height(self): return 60, 200

    @property
    def top(self): return self.props.vadjustment.get_value() if self.props.vadjustment and not self.free else 0

    # --- content
    def set_items(self, items, size):
        if size != self.size:
            self.forget_text()
        self.size = size
        self.items = items
        self.index = {it.uri: n for n, it in enumerate(items)}
        gone = self.sel - set(self.index)
        if gone: self.sel -= gone; self.host.selection_changed()
        if self.cursor not in self.index: self.cursor = None
        self.relayout()

    def forget_text(self):
        for i in self.items: i.cache.pop("text", None); i.cache.pop("surf", None)
        self.queue_draw()

    def relayout(self):
        w, h = self.get_allocated_width(), self.get_allocated_height()
        self.cw, self.ch = max(100, self.size + 50), self.size + 46
        self.pos = {}
        if self.free: self._place_free(); self.queue_draw(); return
        self.cols = max(1, int((w - PAD) // self.cw))
        for n, it in enumerate(self.items): self.pos[it.uri] = (PAD / 2 + (n % self.cols) * self.cw, PAD / 2 + (n // self.cols) * self.ch)
        rows = math.ceil(len(self.items) / self.cols)
        self.content_h = max(h, rows * self.ch + PAD)
        v = self.props.vadjustment
        if v: v.configure(min(v.get_value(), max(0, self.content_h - h)), 0, self.content_h, 30, h * .9, h)
        hh = self.props.hadjustment
        if hh: hh.configure(0, 0, w, 10, w, w)
        self.queue_draw()

    def _place_free(self):
        ax, ay, aw, ah = self.area
        taken = []
        rows, cols = max(1, int((ah - 8) // self.ch)), max(1, int(aw // self.cw))
        at = {it.uri: self.fixed[it.uri] for it in self.items if it.uri in self.fixed}
        if self.grid: at = on_grid(at, cols, rows, self.cw, self.ch)
        for it in self.items:
            if it.uri in at:
                r, t = at[it.uri]
                x = min(max(ax, ax + aw - r), ax + aw - self.cw * .6); y = min(max(ay, ay + t), ay + ah - self.ch * .6)
                self.pos[it.uri] = (x, y); taken.append((x, y))
        slots = ((ax + aw - (c + 1) * self.cw, ay + 8 + r * self.ch) for c in range(cols) for r in range(rows))
        for it in self.items:
            if it.uri in self.pos: continue
            for x, y in slots:
                if all(abs(x - a) >= self.cw * .7 or abs(y - b) >= self.ch * .7 for a, b in taken): self.pos[it.uri] = (x, y); break
            else: self.pos[it.uri] = (ax + aw - self.cw, ay + 8)

    def visible(self):
        if self.free: return self.items
        top, h = self.top, self.get_allocated_height()
        a, b = max(0, int((top - PAD) // self.ch)), int((top + h) // self.ch) + 1
        return self.items[a * self.cols:b * self.cols]

    # --- drawing
    def text(self, it):
        long = it.uri in self.sel and it.uri == self.cursor
        key = (it.name, self.cw, long)
        t = it.cache.get("text")
        if t and t[0] == key: return t[1]
        l = self.create_pango_layout(it.name)
        l.set_width((self.cw - 8) * Pango.SCALE); l.set_alignment(Pango.Alignment.CENTER); l.set_wrap(Pango.WrapMode.WORD_CHAR)
        l.set_ellipsize(Pango.EllipsizeMode.END); l.set_height(-6 if long else -2)
        it.cache["text"] = (key, l)
        return l

    def rects(self, it):
        """(icon rectangle, label rectangle) in widget coordinates."""
        x, y = self.pos[it.uri]; y -= self.top
        r = self.text(it).get_pixel_extents()[1]
        return (x + (self.cw - self.size) / 2, y + 3, self.size, self.size), (x + 4 + r.x - 4, y + self.size + 6, r.width + 8, r.height + 2)

    def lit(self): return self.has_focus() or bool(self.host.editing())

    def draw(self, w, cr):
        from gi.repository import PangoCairo
        self.host.paint_background(cr, self.get_allocated_width(), self.get_allocated_height())
        ok, clip = Gdk.cairo_get_clip_rectangle(cr)
        scale = self.get_scale_factor()
        lit = self.lit()
        for it in self.visible():
            if it.uri not in self.pos: continue
            (ix, iy, s, _), (lx, ly, lw, lh) = self.rects(it)
            if ok and (iy > clip.y + clip.height or ly + lh < clip.y or lx + lw < clip.x and ix + s < clip.x or min(lx, ix) > clip.x + clip.width): continue
            on = it.uri in self.sel or it.uri == self.over
            surf = images.item_surface(it, self.size, scale, self.queue_draw)
            ghost = it.hidden or it.volume and not it.mount or it.uri in self.host.cut_uris()
            cr.save()
            if ghost: cr.push_group()
            cr.set_source_surface(surf, ix, iy); cr.paint()
            if on: cr.set_source_rgba(0, 0, .05, .38); cr.mask_surface(surf, ix, iy)
            if ghost: cr.pop_group_to_source(); cr.paint_with_alpha(.5)
            cr.restore()
            if self.host.editing() is it: continue
            lay = self.text(it)
            tx, ty = self.pos[it.uri][0] + 4, ly + 1
            if on:
                rounded(cr, lx, ly, lw, lh, min(8, lh / 2))
                cr.set_source_rgb(*(accent_rgb() if lit or it.uri == self.over else (.55, .57, .62))); cr.fill()
                cr.set_source_rgb(1, 1, 1)
            elif self.free:
                cr.set_source_rgba(0, 0, 0, .28)
                for dx, dy in ((0, 1), (1, 1), (-1, 1), (0, 2), (1, 2)): cr.move_to(tx + dx, ty + dy); PangoCairo.show_layout(cr, lay)
                cr.set_source_rgba(0, 0, 0, .55); cr.move_to(tx, ty + 1); PangoCairo.show_layout(cr, lay)
                cr.set_source_rgb(1, 1, 1)
            else: cr.set_source_rgb(*ink())
            cr.move_to(tx, ty); PangoCairo.show_layout(cr, lay)
        if self.band:
            x0, y0, x1, y1 = self.band
            x, y, bw, bh = min(x0, x1), min(y0, y1) - self.top, abs(x1 - x0), abs(y1 - y0)
            cr.rectangle(x + .5, y + .5, bw, bh); cr.set_source_rgba(.5, .5, .55, .28); cr.fill_preserve()
            cr.set_source_rgba(.95, .95, 1, .9) if self.free else cr.set_source_rgba(.45, .45, .5, .9); cr.set_line_width(1); cr.stroke()
        if self.over == "":
            c = accent_rgb(); cr.set_source_rgba(*c, .8); cr.set_line_width(3)
            cr.rectangle(1.5, 1.5, self.get_allocated_width() - 3, self.get_allocated_height() - 3); cr.stroke()

    def item_at(self, x, y):
        for it in reversed(self.visible()):
            if it.uri not in self.pos: continue
            for rx, ry, rw, rh in self.rects(it):
                if rx <= x <= rx + rw and ry <= y <= ry + rh: return it
        return None

    # --- selection
    def selected(self): return [i for i in self.items if i.uri in self.sel]

    def select(self, uris, cursor=None, scroll=True):
        self.sel = {u for u in uris if u in self.index}
        self.cursor = cursor or next(iter(self.sel), None)
        if self.cursor and scroll: self.show_item(self.cursor)
        self.queue_draw(); self.host.selection_changed()

    def select_all(self): self.sel = set(self.index); self.queue_draw(); self.host.selection_changed()

    def show_item(self, uri):
        v = self.props.vadjustment
        if self.free or not v or uri not in self.pos: return
        y = self.pos[uri][1]
        v.clamp_page(y - 4, y + self.ch)

    # --- mouse
    def press(self, w, e):
        self.grab_focus()
        self.host.finish_edit()
        if self.slow: GLib.source_remove(self.slow); self.slow = 0
        it = self.item_at(e.x, e.y)
        ctrl, shift = e.state & Gdk.ModifierType.CONTROL_MASK, e.state & Gdk.ModifierType.SHIFT_MASK
        if e.type == Gdk.EventType._2BUTTON_PRESS and e.button == 1:
            self.pressed = None
            if it: self.host.open_items(self.selected() or [it])
            return True
        if e.type != Gdk.EventType.BUTTON_PRESS: return True
        if e.button == 3 or e.button == 1 and ctrl and conf.get("mouse", "ctrl_click"):
            if it and it.uri not in self.sel: self.select([it.uri], it.uri, False)
            elif not it and self.sel: self.select([])
            self.host.popup(self.selected(), e)
            return True
        if e.button == 2:
            if it: self.select([it.uri], it.uri, False); self.host.open_items([it], new=True)
            return True
        if e.button in (8, 9): self.host.navigate(e.button == 8); return True
        if e.button != 1: return False
        was = bool(it and self.sel == {it.uri})
        self.pressed = dict(it=it, x=e.x, y=e.y + self.top, ev=e.copy(), was=was, base=set(self.sel) if ctrl or shift else set(), wait=False)
        if it:
            if ctrl: self.sel ^= {it.uri}; self.cursor = it.uri
            elif shift and self.cursor in self.index:
                a, b = sorted((self.index[self.cursor], self.index[it.uri]))
                self.sel |= {i.uri for i in self.items[a:b + 1]}
            elif it.uri in self.sel: self.pressed["wait"] = True; self.cursor = it.uri
            else: self.sel, self.cursor = {it.uri}, it.uri
        elif not (ctrl or shift): self.sel = set()
        self.queue_draw(); self.host.selection_changed()
        return True

    def motion(self, w, e):
        p = self.pressed
        if not p or not e.state & Gdk.ModifierType.BUTTON1_MASK:
            return False
        if not self.band and not self.drag_check_threshold(int(p["x"]), int(p["y"]), int(e.x), int(e.y + self.top)): return True
        if p["it"]:
            if p["it"].uri not in self.sel: self.sel.add(p["it"].uri)
            self.pressed = None
            self.grab = (p["x"], p["y"] - self.top)
            self.drag_begin_with_coordinates(Gtk.TargetList.new(TARGETS), ACTIONS, 1, p["ev"], int(p["x"]), int(p["y"] - self.top))
            return True
        self.band = (p["x"], p["y"], e.x, e.y + self.top)
        self._band_select()
        self.edge = -1 if e.y < 0 else 1 if e.y > self.get_allocated_height() else 0
        if self.edge and not self.free and not getattr(self, "_auto", 0): self._auto = GLib.timeout_add(40, self._autoscroll)
        return True

    def _band_select(self):
        x0, y0, x1, y1 = self.band
        x0, x1 = sorted((x0, x1)); y0, y1 = sorted((y0 - self.top, y1 - self.top))
        hit = set()
        rows = self.items if self.free else self.items[max(0, int((y0 + self.top - PAD) // self.ch)) * self.cols:(int((y1 + self.top) // self.ch) + 1) * self.cols]
        for it in rows:
            for rx, ry, rw, rh in self.rects(it):
                if rx < x1 and rx + rw > x0 and ry < y1 and ry + rh > y0: hit.add(it.uri); break
        new = self.pressed["base"] ^ hit if self.pressed else hit
        if new != self.sel: self.sel = new; self.host.selection_changed()
        self.queue_draw()

    def _autoscroll(self):
        if not self.band or not self.edge: self._auto = 0; return False
        v = self.props.vadjustment
        v.set_value(min(max(0, v.get_value() + self.edge * 24), v.get_upper() - v.get_page_size()))
        self.band = self.band[:3] + (self.band[3] + self.edge * 24,)
        self._band_select()
        return True

    def release(self, w, e):
        p, self.pressed = self.pressed, None
        if self.band: self.band, self.edge = None, 0; self.queue_draw(); return True
        if not p or e.button != 1 or not p["it"]: return False
        it = p["it"]
        if p["wait"]:
            if self.sel != {it.uri}: self.sel = {it.uri}; self.host.selection_changed()
            elif p["was"] and it.renamable and not conf.get("desktop", "single_click"):
                lx, ly, lw, lh = self.rects(it)[1]
                if lx <= e.x <= lx + lw and ly <= e.y <= ly + lh: self.slow = GLib.timeout_add(max(450, conf.get("mouse", "double_click") + 60), self._slow, it)
            self.queue_draw()
        if conf.get("desktop", "single_click") and not e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.SHIFT_MASK): self.host.open_items([it])
        return True

    def _slow(self, it): self.slow = 0; self.host.start_edit(it); return False

    # --- keyboard
    def key(self, w, e):
        k, mod = Gdk.keyval_name(e.keyval) or "", e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK)
        shift = e.state & Gdk.ModifierType.SHIFT_MASK
        if k in ("Return", "KP_Enter") and not mod and self.sel: self.host.open_items(self.selected()); return True
        if k == "F2" and len(self.sel) == 1: self.host.start_edit(self.selected()[0]); return True
        if k == "Escape": self.select([]); return True
        if k == "Menu" or k == "F10" and shift: self.host.popup(self.selected(), None); return True
        if not mod and k.replace("KP_", "") in ("Left", "Right", "Up", "Down", "Home", "End", "Page_Up", "Page_Down"): self._arrow(k.replace("KP_", ""), shift); return True
        ch = Gdk.keyval_to_unicode(e.keyval)
        if not mod and ch >= 32 and ch != 127 and (ch != 32 or self.typed):
            now = time.monotonic()
            self.typed = (self.typed if now - self.typed_at < 1 else "") + chr(ch).casefold(); self.typed_at = now
            hit = next((i for i in self.items if i.name.casefold().startswith(self.typed)), None)
            if hit: self.select([hit.uri], hit.uri)
            return True
        return False

    def _arrow(self, k, extend):
        if not self.items: return
        if self.cursor not in self.pos: self.select([self.items[0].uri]); return
        x, y = self.pos[self.cursor]
        if k in ("Home", "End"): new = self.items[0 if k == "Home" else -1].uri
        elif not self.free:
            n = self.index[self.cursor]
            page = max(1, self.get_allocated_height() // self.ch) * self.cols
            m = n + {"Left": -1, "Right": 1, "Up": -self.cols, "Down": self.cols, "Page_Up": -page, "Page_Down": page}[k]
            if k == "Down" and m >= len(self.items) and n // self.cols < (len(self.items) - 1) // self.cols: m = len(self.items) - 1
            if k.startswith("Page"): m = min(max(0, m), len(self.items) - 1)
            new = self.items[m].uri if 0 <= m < len(self.items) else self.cursor
        else:
            dx, dy = {"Left": (-1, 0), "Right": (1, 0), "Up": (0, -1), "Down": (0, 1)}.get(k, (0, 0))
            best, new = None, self.cursor
            for u, (a, b) in self.pos.items():
                along, off = (a - x) * dx + (b - y) * dy, abs((a - x) * dy) + abs((b - y) * dx)
                if along > 4 and off <= along * 2 and (best is None or along + 2 * off < best): best, new = along + 2 * off, u
        self.select((self.sel | {new}) if extend else [new], new)

    # --- dragging out
    def drag_begin_(self, w, ctx):
        items = self.selected()
        gx, gy = self.grab
        spots = []
        for it in items:
            (ix, iy, _, _), (lx, ly, _, _) = self.rects(it)
            spots.append((images.item_surface(it, self.size, self.get_scale_factor(), self.queue_draw), self.text(it), ix - gx, iy - gy, self.pos[it.uri][0] + 4 - gx, ly + 1 - gy))
        DRAG.clear()
        DRAG.update(view=self, items=items, uris=[i.uri for i in items], fs=[i.fs for i in items], virtual=all(not i.real for i in items),
                    offsets={i.uri: (self.pos[i.uri][0] - gx, self.pos[i.uri][1] - self.top - gy) for i in items})
        if spots: Gtk.drag_set_icon_surface(ctx, drag_picture(self, spots, self.get_scale_factor()))

    def drag_get(self, w, ctx, data, info, t): data.set_uris([i.uri for i in DRAG.get("items", ()) if not i.uri.startswith("volume:")])
    def drag_end(self, w, ctx): DRAG.clear(); self.over = None; self.queue_draw()

    # --- dropping in
    def _target(self, x, y):
        it = self.item_at(x, y)
        if it and (it.is_dir or it.app) and it.uri not in DRAG.get("uris", ()): return it
        return None

    def drag_motion_(self, w, ctx, x, y, t):
        it = self._target(x, y)
        inside = DRAG.get("view") is self
        if it: a = Gdk.DragAction.COPY if it.app else drop_action(ctx, it.fs, t)
        elif inside and not self.free: a = 0 if bin(int(ctx.get_actions())).count("1") != 1 else drop_action(ctx, None, t)
        elif not self.host.accepts_drops(): a = 0
        else: a = drop_action(ctx, self.host.fs(), t)
        over = it.uri if it else ("" if a and not inside and not self.free else None)
        if over != self.over: self.over = over; self.queue_draw()
        Gdk.drag_status(ctx, a, t)
        v = self.props.vadjustment
        if not self.free and v:                                    # scroll when held near the edge
            h = self.get_allocated_height()
            if y < 24: v.set_value(v.get_value() - 12)
            elif y > h - 24: v.set_value(min(v.get_value() + 12, v.get_upper() - v.get_page_size()))
        return True

    def drag_leave_(self, *a):
        if self.over is not None: self.over = None; self.queue_draw()

    def drag_drop_(self, w, ctx, x, y, t):
        target = self.drag_dest_find_target(ctx, None)
        if not target or target.name() == "NONE": return False
        self.drag_get_data(ctx, target, t)
        return True

    def drag_received(self, w, ctx, x, y, data, info, t):
        uris = data.get_uris() or []
        it = self._target(x, y)
        a = ctx.get_selected_action() or drop_action(ctx, it.fs if it else self.host.fs(), t)
        moving_here = self.free and not it and DRAG.get("view") is self and a != Gdk.DragAction.COPY
        offsets = dict(DRAG.get("offsets", {}))
        Gtk.drag_finish(ctx, bool(uris) or moving_here, False, t)
        if moving_here:
            for u, (dx, dy) in offsets.items(): self.put(u, x + dx, y + dy)
            self.relayout(); self.settle(); self.host.positions_changed()
            return
        if not uris: return
        if it and it.app: self.host.open_with(it.app, uris)
        else: self.host.drop(uris, it, a, (x, y))

    # --- desktop positions
    def settle(self, uris=None):
        """With the grid on, where things were put is from now on the cell they went to."""
        if not self.grid: return
        ax, ay, aw, ah = self.area
        for u in self.pos if uris is None else uris & set(self.pos):
            x, y = self.pos[u]; self.fixed[u] = (round(ax + aw - x), round(y - ay))

    def put(self, uri, x, y):
        ax, ay, aw, ah = self.area
        x, y = min(max(x, ax - self.cw * .3), ax + aw - self.cw * .7), min(max(y, ay), ay + ah - self.ch * .7)
        self.fixed[uri] = (round(ax + aw - x), round(y - ay))
        if uri in self.pos: self.pos[uri] = (x, y)


class IconView(Gtk.Overlay):
    """The canvas with its scroll bars and the field for renaming in place."""

    def __init__(self, host, free=False):
        super().__init__()
        self.host = host
        self.canvas = Canvas(self, free)
        self.item = None
        if free: self.add(self.canvas)
        else:
            self.sw = scrolled(self.canvas, Gtk.PolicyType.NEVER, Gtk.PolicyType.ALWAYS, corner=True)
            self.add(self.sw)
        self.entry = Gtk.Entry(no_show_all=True, has_frame=True, xalign=.5)
        self.entry.get_style_context().add_class("rename")
        self.entry.connect("activate", lambda *a: self.finish_edit())
        self.entry.connect("focus-out-event", lambda *a: self.finish_edit())
        self.entry.connect("key-press-event", self._key)
        self.add_overlay(self.entry)
        self.connect("get-child-position", self._where)

    # what the canvas asks; most of it is passed on
    def __getattr__(self, n): return ask(self, "host", n)
    def editing(self): return self.item

    def _where(self, o, child, rect):
        if child is not self.entry or not self.item or self.item.uri not in self.canvas.pos: return False
        (_, _, _, _), (lx, ly, lw, lh) = self.canvas.rects(self.item)
        w = max(self.canvas.cw + 20, min(260, int(lw) + 40)); h = self.entry.get_preferred_height()[1]
        cx = self.canvas.pos[self.item.uri][0] + self.canvas.cw / 2
        rect.x, rect.y, rect.width, rect.height = int(max(0, cx - w / 2)), int(ly - 2), int(w), h
        return True

    def start_edit(self, item):
        if not item.renamable: self.get_toplevel().error_bell(); return
        self.canvas.show_item(item.uri)
        self.item = item
        raw = item.info.get_edit_name() if item.info and not item.app else item.name
        self.entry.set_text(raw)
        self.entry.show(); self.queue_resize(); self.canvas.queue_draw()
        self.entry.grab_focus()
        self.entry.select_region(0, len(split_ext(raw, item.is_dir)[0]))

    def finish_edit(self, cancel=False):
        it, self.item = self.item, None
        if not it: return False
        text = self.entry.get_text().strip()
        self.entry.hide(); self.canvas.grab_focus(); self.canvas.queue_draw()
        if not cancel and text and text != it.name: self.host.rename_item(it, text)
        return False

    def _key(self, w, e):
        if e.keyval == Gdk.KEY_Escape: self.finish_edit(True); return True
        return False

    def close(self): pass                                           # must exist, or it would reach the window's own close()
    def set_items(self, items): self.canvas.set_items(items, self.host.icon_size())
    def selected(self): return self.canvas.selected()
    def select(self, uris): self.canvas.select(uris)
    def select_all(self): self.canvas.select_all()
    def focus_view(self): self.canvas.grab_focus()
