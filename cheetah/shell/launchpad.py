"""Launchpad: every program on the computer in pages of big icons, with folders and a search field.

It lives in the shell, and the picture behind it and the icons are made ready before they are asked for, so it opens at once. The order and the folders are kept in
launchpad.json beside cheetah.conf."""
import json
import math
import os
import shutil
import time

import cairo
import gi
gi.require_version("PangoCairo", "1.0")
from gi.repository import PangoCairo

from .. import appdb, config
from ..appdb import UTILITIES, category
from ..config import conf
from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, accent_rgb, alert, pinstripes, rounded, spawn
from .dock import paint_icon

ME = "org.cheetah.Launchpad.desktop"
# what comes first, the way a new Mac's Applications folder looked; names are desktop ids, the first one installed wins
FIRST = (("org.cheetah.Finder.desktop",), ("org.cheetah.Preferences.desktop",), ("org.cheetah.TextEdit.desktop",), ("org.cheetah.Preview.desktop",),
         ("org.cheetah.Player.desktop",), ("org.cheetah.Sherlock.desktop",), ("org.cheetah.Calculator.desktop",), ("org.cheetah.Clock.desktop",),
         ("org.cheetah.Photos.desktop",), ("org.cheetah.Camera.desktop",), ("org.cheetah.Weather.desktop",),
         ("org.cheetah.Stickies.desktop",), ("org.gnome.Contacts.desktop",), ("org.gnome.SimpleScan.desktop", "simple-scan.desktop"),
         ("org.gnome.Chess.desktop", "gnome-chess.desktop"), ("libreoffice-writer.desktop",), ("libreoffice-calc.desktop",), ("libreoffice-impress.desktop",))
DURATION = .18
BEGIN = .25                    # how far in the first frame already is, so that the key is seen to have done something


def layout_file(): return os.path.join(os.path.dirname(config.path()), "launchpad.json")


def default_layout(apps):
    """[id, ..., {"folder": name, "apps": [id, ...]}, ...]"""
    have = {a.get_id(): a for a in apps}
    out, used = [], set()
    for names in FIRST:
        k = next((n for n in names if n in have), None)
        if k: out.append(k); used.add(k)
    top = len(out)
    util = [k for k in UTILITIES if k in have and k not in used]; used.update(util)
    rest = sorted((a for a in apps if a.get_id() not in used), key=lambda a: a.get_name().casefold())
    for a in rest:
        if category(a) == "Utilities": util.append(a.get_id())
    games = [a.get_id() for a in rest if category(a) == "Games"]
    out += [a.get_id() for a in rest if category(a) is None]
    if util: out.insert(top, {"folder": "Utilities", "apps": util})
    if games: out.append({"folder": "Games", "apps": games})
    return out


def reconcile(layout, apps):
    """Drop what was uninstalled; put what is new where it belongs."""
    have = {a.get_id(): a for a in apps}
    out, seen = [], set()
    for e in layout:
        if isinstance(e, dict):
            inner = [k for k in e.get("apps", []) if k in have and k not in seen]; seen.update(inner)
            if inner: out.append({"folder": str(e.get("folder") or "Untitled"), "apps": inner})
        elif isinstance(e, str) and e in have and e not in seen: out.append(e); seen.add(e)
    for a in sorted((a for a in apps if a.get_id() not in seen), key=lambda a: a.get_name().casefold()):
        f = next((e for e in out if isinstance(e, dict) and e["folder"] == category(a)), None)
        (f["apps"] if f else out).append(a.get_id())
    return out


def take_away(layout, ids, but=None):
    """Remove programs from wherever they are except one folder, and folders that are empty after that."""
    for e in layout:
        if isinstance(e, dict) and e is not but: e["apps"][:] = [k for k in e["apps"] if k not in ids]
    layout[:] = [e for e in layout if (e["apps"] if isinstance(e, dict) else e not in ids)]


def gather(layout, ids, into=None, name="Untitled"):
    """Put programs together in a folder: into, or a new one where the first of them was. Gives the folder."""
    if into is None:
        i = next((n for n, e in enumerate(layout) if (ids[0] in e["apps"] if isinstance(e, dict) else e == ids[0])), len(layout))
        into = {"folder": name, "apps": []}; layout.insert(i, into)
    into["apps"] += [k for k in ids if k not in into["apps"]]
    take_away(layout, ids, into)
    return into


def bring_out(layout, ids):
    """Programs leave their folder and stand after it."""
    i = next((n for n, e in enumerate(layout) if isinstance(e, dict) and ids[0] in e["apps"]), len(layout) - 1)
    f = layout[i] if 0 <= i < len(layout) else None
    take_away(layout, ids)
    i = next((n + 1 for n, e in enumerate(layout) if e is f), min(i, len(layout)))
    layout[i:i] = ids


def blurred(path, color, mode, w, h):
    """The desktop picture, out of focus, the size of the screen."""
    from ..finder.desktop import paint_picture
    sw, sh = max(8, w // 24), max(8, h // 24)
    small = cairo.ImageSurface(cairo.FORMAT_RGB24, sw, sh)
    cr = cairo.Context(small)
    c = Gdk.RGBA(); c.parse(color or "#2f5b9d"); Gdk.cairo_set_source_rgba(cr, c); cr.paint()
    if path:
        try:
            bw, bh = max(16, w // 6), max(16, h // 6)
            pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, bw, bh, True) if mode != "tile" else GdkPixbuf.Pixbuf.new_from_file(path)
            big = cairo.ImageSurface(cairo.FORMAT_RGB24, bw, bh)
            bc = cairo.Context(big); Gdk.cairo_set_source_rgba(bc, c); bc.paint()
            if mode == "tile": bc.scale(1 / 6, 1 / 6); paint_picture(bc, pb, 0, 0, w, h, "tile")
            else: paint_picture(bc, pb, 0, 0, bw, bh, "fill" if mode == "span" else mode)
            cr.scale(sw / bw, sh / bh); cr.set_source_surface(big); cr.get_source().set_filter(cairo.FILTER_GOOD); cr.paint()
        except GLib.Error: pass
    out = small
    for f in (6, 24):                                  # two soft steps up: a smooth blur, cheaply
        s = cairo.ImageSurface(cairo.FORMAT_RGB24, max(1, w * f // 24 if f < 24 else w), max(1, h * f // 24 if f < 24 else h))
        c2 = cairo.Context(s); c2.scale(s.get_width() / out.get_width(), s.get_height() / out.get_height())
        c2.set_source_surface(out); c2.get_source().set_filter(cairo.FILTER_BILINEAR); c2.get_source().set_extend(cairo.EXTEND_PAD); c2.paint()
        out = s
    return out


def add_to_desktop(source, desktop=None):
    """A copy on the desktop, marked as yours to run, and to show even where .desktop files are hidden. One that is there already is left alone."""
    desktop = desktop or GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DESKTOP)
    if not desktop or os.path.realpath(desktop) == os.path.realpath(os.path.expanduser("~")): desktop = os.path.expanduser("~/Desktop")
    to = os.path.join(desktop, os.path.basename(source))
    if os.path.exists(to): return to
    key = GLib.KeyFile()
    try:
        os.makedirs(desktop, exist_ok=True)
        key.load_from_file(source, GLib.KeyFileFlags.KEEP_COMMENTS | GLib.KeyFileFlags.KEEP_TRANSLATIONS)
        key.set_boolean("Desktop Entry", "X-Cheetah-OnDesktop", True)
        key.save_to_file(to); os.chmod(to, 0o755)
    except (OSError, GLib.Error) as e: alert(None, "It could not be put on the desktop.", str(e)); return None
    return to


def own_launcher(source, ident):
    """The path of a launcher you can change."""
    mine = os.path.join(GLib.get_user_data_dir(), "applications")
    if os.access(source, os.W_OK): return source
    to = os.path.join(mine, ident)
    if not os.path.exists(to):
        os.makedirs(mine, exist_ok=True); shutil.copyfile(source, to)
    return to


class Launchpad(Gtk.Window):
    def __init__(self, shell):
        super().__init__(type=Gtk.WindowType.POPUP, app_paintable=True, title="Launchpad")
        self.shell = shell
        self.set_visual(self.get_screen().get_rgba_visual() or self.get_screen().get_system_visual())
        self.add_events(Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK |
                        Gdk.EventMask.SCROLL_MASK | Gdk.EventMask.SMOOTH_SCROLL_MASK | Gdk.EventMask.KEY_PRESS_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("button-release-event", self.release), ("motion-notify-event", self.motion),
                     ("scroll-event", self.scroll), ("key-press-event", self.key)): self.connect(s, f)
        self.icons, self.bg, self.bgs = {}, None, {}               # bgs: the picture behind, for each size of screen
        self.isz, self.icon_key, self.warming, self.practised = 0, None, 0, False
        self.layout, self.open_folder, self.query, self.editing = [], None, "", None
        self.page, self.page_x, self.sel, self.fpage, self.fper = 0, 0.0, -1, 0, 1
        self.t, self.t_to, self.t_start, self.ticking = 0.0, 0.0, 0, 0
        self.pressed = self.drag = self.menu = None
        self.fresh = False                                        # the name being edited was made up: typing replaces it
        self.marked = []                                          # programs chosen with Control, to be moved together
        self.edge_since, self.scroll_acc, self.hover = 0, 0.0, None
        self.geo = Gdk.Rectangle()
        appdb.db().listeners.append(self.apps_changed)
        Gtk.IconTheme.get_default().connect("changed", lambda *a: (self.icons.clear(), self.queue_draw(), self.warm_soon()))
        conf.watch(self.warm_soon)                                  # another desktop picture or colour
        self.load()

    # --- what is shown
    def apps(self): return [a for a in appdb.db().visible() if a.get_id() and a.get_id() != ME]

    def load(self):
        try:
            with open(layout_file()) as f: data = json.load(f)
            lay = data.get("layout") if isinstance(data, dict) else None
        except (OSError, ValueError): lay = None
        apps = self.apps()
        self.layout = reconcile(lay, apps) if isinstance(lay, list) else default_layout(apps)

    def save(self):
        p = layout_file()
        os.makedirs(os.path.dirname(p), mode=0o700, exist_ok=True)
        tmp = p + ".new"
        with open(tmp, "w") as f: json.dump({"layout": self.layout}, f, indent=1)
        os.replace(tmp, p)

    def apps_changed(self):
        if self.drag: return
        self.layout = reconcile(self.layout, self.apps()); self.icons.clear()
        if self.get_visible(): self.queue_draw()
        self.warm_soon()

    def shown(self):
        """The entries on screen: search hits, or the layout (with a gap while something is dragged)."""
        if self.query:
            return [a.get_id() for a in appdb.db().search(self.query) if a.get_id() != ME]
        if self.drag and self.drag["from"] is None and self.drag.get("gap") is not None:
            out = list(self.layout); out.insert(min(self.drag["gap"], len(out)), None); return out
        return self.layout

    def app(self, k): return appdb.db().get(k)

    def name(self, e):
        if isinstance(e, dict): return e["folder"]
        a = self.app(e); return a.get_name() if a else ""

    # --- geometry
    def measure(self):
        g = self.geo
        self.isz = 96 if g.height >= 1000 else 80 if g.height >= 780 else 64
        self.top, self.bottom = int(self.isz * .9 + 30), 70
        self.cols = max(4, min(8, int(g.width * .86 // (self.isz * 1.9))))
        self.rows = max(2, min(6, int((g.height - self.top - self.bottom) // (self.isz + 52))))
        self.per = self.cols * self.rows
        self.cw = g.width * .86 / self.cols
        self.ch = (g.height - self.top - self.bottom) / self.rows
        self.x0 = g.width * .07

    def pages(self): return max(1, math.ceil(len(self.shown()) / self.per))

    def cell(self, n, page_x=None):
        """Centre of the icon of entry n."""
        p, k = divmod(n, self.per)
        r, c = divmod(k, self.cols)
        off = (p - (self.page_x if page_x is None else page_x)) * self.geo.width
        return self.x0 + (c + .5) * self.cw + off, self.top + r * self.ch + self.isz * .5 + 8

    def at(self, x, y):
        """(index, how) under a point: how is 'icon' near the middle, 'cell' elsewhere in its square; None in the margins."""
        if y < self.top or y > self.geo.height - self.bottom + 10: return None, None
        c, r = int((x - self.x0) // self.cw), int((y - self.top) // self.ch)
        if not (0 <= c < self.cols and 0 <= r < self.rows): return None, None
        n = self.page * self.per + r * self.cols + c
        cx, cy = self.cell(n, self.page)
        return n, "icon" if abs(x - cx) < self.isz * .5 and -self.isz * .5 < y - cy < self.isz * .5 + 22 else "cell"

    # folder panel: a band across the screen under the folder's row
    def panel(self):
        f = self.open_folder
        n = len(f["apps"]); cols = min(self.cols, max(1, n))
        fit = max(1, int((self.geo.height - 150) // self.ch))
        rows = max(1, min(fit, math.ceil(n / self.cols)))
        self.fper = rows * cols
        w = min(self.geo.width - 80, self.cw * max(cols, 4) + 40)
        h = rows * self.ch + 56 + (22 if n > self.fper else 0)
        cx, cy = self.cell(self.layout.index(f), self.page) if f in self.layout else (self.geo.width / 2, self.geo.height / 2)
        y = cy + self.isz * .5 + 30
        if y + h > self.geo.height - 20: y = max(20, cy - self.isz * .5 - 30 - h)
        return (self.geo.width - w) / 2, y, w, h, cols

    def fpages(self): self.panel(); return max(1, math.ceil(len(self.open_folder["apps"]) / self.fper))

    def fshown(self):
        """Indexes of the folder's programs on its current page."""
        self.panel(); self.fpage = max(0, min(self.fpage, self.fpages() - 1))
        return range(self.fpage * self.fper, min(len(self.open_folder["apps"]), (self.fpage + 1) * self.fper))

    def panel_cell(self, k):
        x, y, w, h, cols = self.panel()
        r, c = divmod(k - self.fpage * self.fper, cols)
        return x + (w - cols * self.cw) / 2 + (c + .5) * self.cw, y + 46 + r * self.ch + self.isz * .5

    def panel_at(self, px, py):
        x, y, w, h, cols = self.panel()
        if not (x <= px <= x + w and y <= py <= y + h): return None, False
        for k in self.fshown():
            cx, cy = self.panel_cell(k)
            if abs(px - cx) < self.cw / 2 and abs(py - cy) < self.ch / 2: return k, True
        return None, True

    # --- opening and closing
    def toggle(self):
        if self.get_visible() and self.t_to > 0: self.close()
        else: self.present_all()

    def prepare(self):
        """All that opening needs for the screen the pointer is on. What was made before is kept."""
        d = Gdk.Display.get_default()
        _, px, py = d.get_default_seat().get_pointer().get_position()
        self.geo = (d.get_monitor_at_point(px, py) or d.get_primary_monitor() or d.get_monitor(0)).get_geometry()
        self.measure()
        self.realize()
        if self.icon_key != (self.isz, self.get_scale_factor()): self.icon_key = (self.isz, self.get_scale_factor()); self.icons.clear()
        from ..finder.desktop import picture_path
        p, w, h = picture_path(), self.geo.width, self.geo.height
        try: m = os.path.getmtime(p) if p else 0
        except OSError: m = 0
        size, key = (w, h, self.get_scale_factor()), (p, m, conf.get("desktop", "color"), conf.get("desktop", "mode"))
        if self.bgs.get(size, (None,))[0] != key:
            # kept on the X server: every frame of the animation paints it, and sending it each time is slow
            s = self.get_window().create_similar_surface(cairo.CONTENT_COLOR, w, h)
            cr = cairo.Context(s); cr.set_source_surface(blurred(p, key[2], key[3], w, h)); cr.paint()
            self.bgs[size] = (key, s)
        self.bg = self.bgs[size][1]

    def warm_soon(self, delay=1000):
        """Make ready for the next opening once things are quiet."""
        if self.warming: GLib.source_remove(self.warming)
        self.warming = GLib.timeout_add(delay, self.warm)

    def warm(self):
        self.warming = 0
        if self.get_visible(): return False
        self.prepare()
        self.layout = reconcile(self.layout, self.apps())
        rest = [k for e in self.layout for k in (e["apps"] if isinstance(e, dict) else [e])]

        def step():                                            # one icon at a time, so nothing else has to wait
            if self.warming != source or self.get_visible(): return False
            while rest:
                k = rest.pop(0)
                if k not in self.icons: self.icon(k); return True
            self.warming = 0
            if self.practised: return False
            self.practised = True
            # drawn once where nobody sees it: the first drawing also has to find the fonts
            s = self.get_window().create_similar_surface(cairo.CONTENT_COLOR_ALPHA, self.geo.width, self.geo.height)
            self.t = 1.0; self.draw(self, cairo.Context(s)); self.t = 0.0
            return False
        source = self.warming = GLib.idle_add(step, priority=GLib.PRIORITY_LOW)
        return False

    def present_all(self):
        if self.warming: GLib.source_remove(self.warming); self.warming = 0
        self.query, self.open_folder, self.editing, self.sel, self.drag = "", None, None, -1, None
        self.marked = []
        self.layout = reconcile(self.layout, self.apps())
        self.prepare()
        self.page = min(self.page, self.pages() - 1); self.page_x = self.page
        self.move(self.geo.x, self.geo.y); self.resize(self.geo.width, self.geo.height)
        self.set_size_request(self.geo.width, self.geo.height)
        self.show()
        self.get_window().move_resize(self.geo.x, self.geo.y, self.geo.width, self.geo.height)
        self.grab()
        self.fade(1.0)

    def grab(self, tries=12):
        w = self.get_window()
        if not w or not self.get_visible(): return False
        st = Gdk.Display.get_default().get_default_seat().grab(w, Gdk.SeatCapabilities.ALL, True, None, None, None, None)
        if st != Gdk.GrabStatus.SUCCESS and tries: GLib.timeout_add(50, lambda: self.grab(tries - 1) and False)
        return False

    def close(self, then=None):
        self.after = then
        if self.editing is not None: self.finish_rename()
        self.warm_soon()
        Gdk.Display.get_default().get_default_seat().ungrab()
        self.fade(0.0)

    def fade(self, to):
        if to: self.t = max(self.t, BEGIN)
        # opening, the clock starts when the first frame is on the screen (see draw), however long that one takes
        self.t_to, self.t_from, self.t_start = to, self.t, 0 if to else time.monotonic()
        if not conf.get("appearance", "animations"): self.t = to; self.arrived(); return self.queue_draw()
        self.animate()

    def animate(self):
        if not self.ticking: self.ticking = self.add_tick_callback(self.tick)

    def tick(self, w, clock):
        now = time.monotonic()
        k = min(1.0, (now - self.t_start) / DURATION) if self.t_start else 0.0
        e = 1 - (1 - k) ** 3
        self.t = self.t_from + (self.t_to - self.t_from) * e
        target = self.page
        self.page_x += (target - self.page_x) * .28
        if abs(target - self.page_x) < .002: self.page_x = target
        self.queue_draw()
        if k >= 1 and self.page_x == target and not (self.drag and self.drag.get("edge")):
            self.ticking = 0; self.arrived(); return False
        if self.drag and self.drag.get("edge"): self.edge_flip()
        return True

    def arrived(self):
        if self.t_to == 0 and self.get_visible():
            self.hide()
            fn, self.after = getattr(self, "after", None), None
            if fn: fn()

    # --- painting
    def icon(self, k):
        if k in self.icons: return self.icons[k]
        a = self.app(k); s = None
        size = int(self.isz)
        th = Gtk.IconTheme.get_default()
        gic = a.get_icon() if a else None
        info = th.lookup_by_gicon_for_scale(gic, size, self.get_scale_factor(), Gtk.IconLookupFlags.FORCE_SIZE) if gic else None
        if not info: info = th.lookup_icon("application-x-executable", size, Gtk.IconLookupFlags.FORCE_SIZE)
        try: s = info.load_surface(self.get_window()) if info else None
        except GLib.Error: s = None
        self.icons[k] = s
        return s

    def draw(self, w, cr):
        W, H = self.geo.width, self.geo.height
        a = self.t
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        cr.new_path()
        if self.bg: cr.set_source_surface(self.bg, 0, 0); cr.paint_with_alpha(a)
        cr.set_source_rgba(0, 0, 0, .30 * a); cr.paint()
        self.draw_search(cr, a)
        grow = 1.12 - .12 * a                      # icons settle into place as it opens
        cr.save(); cr.translate(W / 2, H / 2); cr.scale(grow, grow); cr.translate(-W / 2, -H / 2)
        items = self.shown()
        lo, hi = int(math.floor(self.page_x)) * self.per, (int(math.ceil(self.page_x)) + 1) * self.per
        dim = .35 if self.open_folder else 1.0
        for n in range(max(0, lo), min(len(items), hi)):
            e = items[n]
            if e is None: continue
            if self.drag and self.drag["entry"] is e and self.drag["from"] is None and not self.query: continue
            cx, cy = self.cell(n)
            if cx < -self.cw or cx > W + self.cw: continue
            target = self.drag and self.drag.get("over") == n
            self.draw_entry(cr, e, cx, cy, a * (dim if e is not self.open_folder else 1.0), n == self.sel, target, pressed=self.pressed and self.pressed.get("index") == n and not self.drag)
        cr.restore()
        if not self.query and self.pages() > 1: self.draw_dots(cr, a)
        if self.marked and not self.drag:
            n = len(self.marked)
            self.text(cr, "%d program%s selected. Drag %s onto another, or right-click for folders." % (n, "" if n == 1 else "s", "it" if n == 1 else "them"), W / 2, H - self.bottom / 2 - 32, 12, (1, 1, 1, .9 * a), shadow=True)
        if not items and self.query:
            self.text(cr, "No Results", W / 2, H / 2 - 20, 20, (1, 1, 1, .8 * a), bold=True)
        if self.open_folder: self.draw_panel(cr, a)
        if self.drag and self.drag.get("moved"):
            x, y = self.drag["at"]
            for k, e in reversed(list(enumerate(self.drag["more"][:3], 1))): self.draw_entry(cr, e, x + 9 * k, y - 9 * k, .7 * a, False, False, label=False)
            self.draw_entry(cr, self.drag["entry"], x, y, .9 * a, False, False, scale=1.1, label=False)
            if self.drag["more"]: self.badge(cr, x + self.isz * .42, y - self.isz * .42, a, str(len(self.drag["more"]) + 1))
        if self.t_to and not self.t_start and self.get_visible(): self.t_start = time.monotonic()

    def draw_entry(self, cr, e, cx, cy, alpha, selected, target, pressed=False, scale=1.0, label=True):
        s = self.isz * scale
        if selected or target:
            cr.set_source_rgba(1, 1, 1, .22 * alpha); rounded(cr, cx - s * .62, cy - s * .58, s * 1.24, s * 1.24 + 22, 14); cr.fill()
        if isinstance(e, dict): self.draw_folder_icon(cr, e, cx, cy, s, alpha)
        else: paint_icon(cr, self.icon(e), cx, cy, s, alpha * (.55 if pressed else 1))
        if e in self.marked and label: self.badge(cr, cx + s * .4, cy - s * .4, alpha)
        if label:
            name = self.name(e) if not (self.editing is not None and e is self.open_folder) else self.name(e)
            self.text(cr, name, cx, cy + s * .5 + 6, 11, (1, 1, 1, alpha), width=self.cw - 8, shadow=True)

    def badge(self, cr, x, y, a, text=None):
        """A blue disc with a tick, or with a number."""
        r, c = 10, accent_rgb()
        cr.new_path(); cr.arc(x, y, r, 0, 7); cr.set_source_rgba(*c, a); cr.fill_preserve(); cr.set_source_rgba(1, 1, 1, a); cr.set_line_width(2); cr.stroke()
        if text: self.text(cr, text, x, y - 8, 10, (1, 1, 1, a), bold=True)
        else: cr.move_to(x - 4.5, y); cr.line_to(x - 1.2, y + 3.6); cr.line_to(x + 4.6, y - 3.6); cr.stroke()

    def draw_folder_icon(self, cr, e, cx, cy, s, alpha):
        x, y = cx - s * .42, cy - s * .42
        g = cairo.LinearGradient(0, y, 0, y + s * .84)
        g.add_color_stop_rgba(0, 1, 1, 1, .42 * alpha); g.add_color_stop_rgba(1, .85, .88, .93, .28 * alpha)
        rounded(cr, x, y, s * .84, s * .84, s * .16); cr.set_source(g); cr.fill_preserve()
        cr.set_source_rgba(1, 1, 1, .55 * alpha); cr.set_line_width(1); cr.stroke()
        small = s * .84 / 3.3
        for k, app in enumerate(e["apps"][:9]):
            r, c = divmod(k, 3)
            paint_icon(cr, self.icon(app), x + s * .84 / 2 + (c - 1) * small * 1.04, y + s * .84 / 2 + (r - 1) * small * 1.04, small * .92, alpha)

    def draw_panel(self, cr, a):
        x, y, w, h, cols = self.panel()
        cr.save()
        rounded(cr, x, y, w, h, 12)
        g = cairo.LinearGradient(0, y, 0, y + h)
        g.add_color_stop_rgba(0, .93, .94, .96, .97 * a); g.add_color_stop_rgba(1, .84, .86, .90, .97 * a)
        cr.set_source(g); cr.fill_preserve(); cr.clip()
        for yy in range(int(y), int(y + h), 4) if pinstripes() else (): cr.set_source_rgba(1, 1, 1, .35 * a); cr.rectangle(x, yy, w, 2); cr.fill()      # pinstripes
        cr.reset_clip(); rounded(cr, x + .5, y + .5, w - 1, h - 1, 12); cr.set_source_rgba(0, 0, 0, .35 * a); cr.set_line_width(1); cr.stroke()
        title = self.editing if self.editing is not None else self.open_folder["folder"]
        tw = self.text(cr, title + ("|" if self.editing is not None and int(time.monotonic() * 2) % 2 == 0 else ""), x + w / 2, y + 12, 15, (.12, .14, .18, a), bold=True)
        if self.editing is not None:
            cr.set_source_rgba(.2, .45, .85, .8 * a); cr.set_line_width(2); rounded(cr, x + w / 2 - tw / 2 - 10, y + 6, tw + 20, 28, 6); cr.stroke()
        apps = self.open_folder["apps"]
        for k in self.fshown():
            app = apps[k]
            if self.drag and self.drag["entry"] == app and self.drag["from"] is self.open_folder: continue
            cx, cy = self.panel_cell(k)
            paint_icon(cr, self.icon(app), cx, cy, self.isz, a * (.55 if self.pressed and self.pressed.get("panel") == k and not self.drag else 1))
            if app in self.marked: self.badge(cr, cx + self.isz * .4, cy - self.isz * .4, a)
            self.text(cr, self.name(app), cx, cy + self.isz * .5 + 6, 11, (.1, .1, .12, a), width=self.cw - 8)
        n = self.fpages()
        if n > 1:
            for k in range(n):
                cr.new_path(); cr.arc(x + w / 2 + (k - (n - 1) / 2) * 16, y + h - 14, 3.5, 0, 7)
                cr.set_source_rgba(.15, .17, .2, (.85 if k == self.fpage else .25) * a); cr.fill()
        cr.restore()

    def draw_search(self, cr, a):
        W = self.geo.width
        w, h = 240, 26
        x, y = (W - w) / 2, self.isz * .45 + 4
        g = cairo.LinearGradient(0, y, 0, y + h); g.add_color_stop_rgba(0, 1, 1, 1, .30 * a); g.add_color_stop_rgba(1, 1, 1, 1, .18 * a)
        rounded(cr, x, y, w, h, h / 2); cr.set_source(g); cr.fill_preserve()
        cr.set_source_rgba(1, 1, 1, .55 * a); cr.set_line_width(1); cr.stroke()
        cr.set_source_rgba(1, 1, 1, .85 * a); cr.set_line_width(1.6)               # the glass
        cr.new_path(); cr.arc(x + 15, y + 12, 5, 0, 7); cr.stroke(); cr.move_to(x + 18.5, y + 15.5); cr.line_to(x + 22, y + 19); cr.stroke()
        if self.query:
            self.text(cr, self.query + ("|" if int(time.monotonic() * 2) % 2 == 0 else ""), x + 30, y + 4, 12, (1, 1, 1, a), align=0, width=w - 40)
        else:
            self.text(cr, "Search", x + 30, y + 4, 12, (1, 1, 1, .6 * a), align=0)

    def draw_dots(self, cr, a):
        n = self.pages(); W, H = self.geo.width, self.geo.height
        x0 = W / 2 - (n - 1) * 9
        for k in range(n):
            cr.new_path(); cr.arc(x0 + k * 18, H - self.bottom / 2, 4, 0, 7)
            cr.set_source_rgba(1, 1, 1, (.95 if k == self.page else .35) * a); cr.fill()

    def text(self, cr, s, x, y, size, rgba, width=None, bold=False, shadow=False, align=.5):
        lay = PangoCairo.create_layout(cr)
        d = Pango.FontDescription("Lucida Grande,DejaVu Sans %s%d" % ("Bold " if bold else "", size)); d.set_absolute_size(size * Pango.SCALE * 1.15)
        lay.set_font_description(d); lay.set_text(s, -1)
        if width: lay.set_width(int(width * Pango.SCALE)); lay.set_ellipsize(Pango.EllipsizeMode.END)
        lay.set_alignment(Pango.Alignment.CENTER if align == .5 else Pango.Alignment.LEFT)
        tw, th = lay.get_pixel_size()
        lx = x - (width / 2 if width and align == .5 else tw / 2 if align == .5 else 0)
        if shadow:
            cr.move_to(lx, y + 1); cr.set_source_rgba(0, 0, 0, .75 * rgba[3]); PangoCairo.show_layout(cr, lay)
        cr.move_to(lx, y); cr.set_source_rgba(*rgba); PangoCairo.show_layout(cr, lay)
        return tw

    # --- pointer
    def press(self, w, e):
        if e.type != Gdk.EventType.BUTTON_PRESS: return True
        if self.menu: return True
        if self.editing is not None:
            x, y, pw, ph, _ = self.panel()
            if not (x <= e.x <= x + pw and y <= e.y <= y + 40): self.finish_rename()
        hit = {"x": e.x, "y": e.y, "button": e.button, "time": e.time}
        if self.open_folder:
            k, inside = self.panel_at(e.x, e.y)
            if inside:
                hit["panel"] = k
                x, y, pw, ph, _ = self.panel()
                if k is None and y <= e.y <= y + 40 and e.button == 1: hit["title"] = True
            else: hit["outside"] = True
        else:
            n, how = self.at(e.x, e.y)
            items = self.shown()
            if n is not None and n < len(items) and how == "icon": hit["index"] = n
        k = self.under(hit)
        if isinstance(k, str) and e.button == 1 and e.state & Gdk.ModifierType.CONTROL_MASK: self.mark(k); self.pressed = None; return True
        self.pressed = hit
        if e.button == 3: self.context(hit, e)
        self.queue_draw()
        return True

    def under(self, hit):
        if hit.get("panel") is not None: return self.open_folder["apps"][hit["panel"]]
        return self.shown()[hit["index"]] if hit.get("index") is not None else None

    def mark(self, k): (self.marked.remove if k in self.marked else self.marked.append)(k); self.queue_draw()

    def motion(self, w, e):
        p = self.pressed
        if p and p["button"] == 1 and not self.query and not self.drag and math.hypot(e.x - p["x"], e.y - p["y"]) > 8:
            if p.get("index") is not None:
                ent = self.shown()[p["index"]]
                more = [k for k in self.marked if k != ent] if ent in self.marked else []
                here = [n for n, x in enumerate(self.layout) if x == ent or x in more]
                self.drag = {"entry": ent, "more": more, "from": None, "gap": p["index"] - sum(n < p["index"] for n in here), "at": (e.x, e.y), "moved": True}
                self.layout[:] = [x for x in self.layout if x is not ent and x not in more]; self.marked = []
            elif p.get("panel") is not None:
                f = self.open_folder
                self.drag = {"entry": f["apps"][p["panel"]], "more": [], "from": f, "at": (e.x, e.y), "moved": True}; self.marked = []
            elif p.get("index") is None and "panel" not in p: p["swipe"] = True
        if self.drag:
            self.drag["at"] = (e.x, e.y)
            if self.drag["from"] is not None:
                x, y, pw, ph, _ = self.panel()
                if not (x - 20 <= e.x <= x + pw + 20 and y - 20 <= e.y <= y + ph + 20): self.leave_folder()
            else: self.drag_over(e.x, e.y)
            self.queue_draw()
        return True

    def leave_folder(self):
        """A program dragged out of its folder goes back among the others."""
        d, f = self.drag, self.drag["from"]
        f["apps"].remove(d["entry"])
        i = self.layout.index(f)
        if not f["apps"]: self.layout.remove(f)
        d["from"], d["gap"] = None, i + 1 if f in self.layout else i
        self.open_folder = None
        self.save()

    def drag_over(self, x, y):
        d = self.drag
        W = self.geo.width
        near = x < 40 and self.page > 0 or x > W - 40 and self.page < self.pages()
        if near and not d.get("edge"): d["edge"], self.edge_since = (-1 if x < 40 else 1), time.monotonic(); self.animate()
        elif not near: d["edge"] = None
        n, how = self.at(x, y)
        if n is None: d["over"] = None; return
        shown = self.shown()
        if how == "icon" and n < len(shown) and shown[n] is not None and isinstance(d["entry"], str):
            d["over"], d["want"] = n, None
            return
        d["over"] = None
        gap = min(n, len(self.layout))
        if gap == d["gap"] or d.get("want") == gap: return
        d["want"] = gap                                   # the others make room only once the pointer rests

        def move():
            if self.drag is d and d.get("want") == gap: d["gap"] = gap; d["want"] = None; self.queue_draw()
            return False
        GLib.timeout_add(420, move)

    def edge_flip(self):
        d = self.drag
        if d and d.get("edge") and time.monotonic() - self.edge_since > .7:
            self.page = max(0, min(self.pages(), self.page + d["edge"])); self.edge_since = time.monotonic()

    def release(self, w, e):
        p, self.pressed = self.pressed, None
        if self.menu: return True
        if self.drag: self.drop(e.x, e.y); return True
        if not p or e.button != 1: self.queue_draw(); return True
        if p.get("swipe"):
            dx = e.x - p["x"]
            if abs(dx) > 60: self.flip(-1 if dx > 0 else 1)
            return True
        if self.marked and self.under(p) is None and not p.get("title"): self.marked = []; self.queue_draw(); return True
        if self.open_folder:
            if p.get("outside"): self.open_folder = None
            elif p.get("title"): self.editing = self.open_folder["folder"]; self.animate_cursor()
            elif p.get("panel") is not None: self.launch(self.open_folder["apps"][p["panel"]])
            self.queue_draw(); return True
        if p.get("index") is not None:
            self.activate(self.shown()[p["index"]])
        else:
            n, how = self.at(e.x, e.y)
            x, y = (self.geo.width - 240) / 2, self.isz * .45 + 4
            if x <= e.x <= x + 240 and y <= e.y <= y + 26: return True          # the search field
            self.close()
        return True

    def drop(self, x, y):
        d, self.drag = self.drag, None
        if d["from"] is not None:                       # let go inside the folder: put it where it was
            self.queue_draw(); return
        over = d.get("over")
        ent = d["entry"]; all_ = [ent] + d["more"]
        if over is not None:
            disp = list(self.layout); disp.insert(min(d["gap"], len(disp)), None)
            target = disp[over] if over < len(disp) else None
            if target is not None and target is not ent:
                if isinstance(target, dict): gather(self.layout, all_, target)
                else: gather(self.layout, [target] + all_, name=self.name_for([target] + all_))
                self.save(); self.queue_draw(); return
        i = min(d["gap"], len(self.layout)); f = self.layout[i] if i < len(self.layout) else None
        take_away(self.layout, d["more"])                         # some may have come from folders
        i = next((n for n, x in enumerate(self.layout) if x is f), min(i, len(self.layout)))
        self.layout[i:i] = all_
        self.save(); self.queue_draw()

    def name_for(self, ids):
        """What a folder of these would be called."""
        a, b = [self.app(k) for k in (ids + ids[:1])[:2]]
        return (category(a) if a else None) or (category(b) if b else None) or self.common(a, b)

    @staticmethod
    def common(a, b):
        names = {"Office": "Office", "Graphics": "Graphics", "AudioVideo": "Music & Movies", "Development": "Developer", "Education": "Education", "Network": "Internet", "Utility": "Accessories"}
        ca = set((a.get_categories() or "").split(";")) if a else set()
        cb = set((b.get_categories() or "").split(";")) if b else set()
        return next((v for k, v in names.items() if k in ca and k in cb), "Untitled")

    def scroll(self, w, e):
        if self.query: return True
        if self.open_folder:
            up = e.direction == Gdk.ScrollDirection.UP or e.direction == Gdk.ScrollDirection.LEFT or (e.direction == Gdk.ScrollDirection.SMOOTH and sum(e.get_scroll_deltas()[1:]) < 0)
            self.fpage = max(0, min(self.fpages() - 1, self.fpage + (-1 if up else 1))); self.queue_draw()
            return True
        dx, dy = 0, 0
        if e.direction == Gdk.ScrollDirection.SMOOTH:
            _, dx, dy = e.get_scroll_deltas(); self.scroll_acc += dx + dy
            if abs(self.scroll_acc) >= 1.5: self.flip(1 if self.scroll_acc > 0 else -1); self.scroll_acc = 0
            return True
        self.flip(1 if e.direction in (Gdk.ScrollDirection.DOWN, Gdk.ScrollDirection.RIGHT) else -1)
        return True

    def flip(self, step):
        p = max(0, min(self.pages() - 1, self.page + step))
        if p != self.page: self.page, self.sel = p, -1; self.animate()

    # --- keys
    def key(self, w, e):
        k = e.keyval
        if self.editing is not None: return self.rename_key(e)
        if k == Gdk.KEY_Escape:
            if self.marked: self.marked = []
            elif self.query: self.query, self.sel = "", -1
            elif self.open_folder: self.open_folder = None
            else: self.close()
        elif k in (Gdk.KEY_F4,): self.close()
        elif k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            items = self.shown()
            n = self.sel if self.sel >= 0 else (0 if self.query else -1)
            if 0 <= n < len(items): self.activate(items[n])
        elif k == Gdk.KEY_BackSpace:
            self.query = self.query[:-1]; self.sel = 0 if self.query else -1; self.page = 0 if self.query else self.page
        elif k in (Gdk.KEY_Left, Gdk.KEY_Right, Gdk.KEY_Up, Gdk.KEY_Down) and not self.open_folder:
            step = {Gdk.KEY_Left: -1, Gdk.KEY_Right: 1, Gdk.KEY_Up: -self.cols, Gdk.KEY_Down: self.cols}[k]
            n = len(self.shown())
            if self.sel < 0: self.sel = self.page * self.per
            else: self.sel = max(0, min(n - 1, self.sel + step))
            if n: self.page = self.sel // self.per; self.animate()
        elif k in (Gdk.KEY_Page_Down, Gdk.KEY_Page_Up): self.flip(1 if k == Gdk.KEY_Page_Down else -1)
        else:
            ch = Gdk.keyval_to_unicode(k)
            if ch and ch >= 32 and not (e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.MOD4_MASK)):
                self.query += chr(ch); self.sel, self.page, self.open_folder = 0, 0, None; self.page_x = 0
            else: return True
        self.queue_draw()
        return True

    def animate_cursor(self):
        def blink():
            if self.editing is None or not self.get_visible(): return False
            self.queue_draw(); return True
        GLib.timeout_add(500, blink)

    def rename_key(self, e):
        k, fresh, self.fresh = e.keyval, self.fresh, False
        if k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter): self.finish_rename()
        elif k == Gdk.KEY_Escape: self.editing = None
        elif k == Gdk.KEY_BackSpace: self.editing = "" if fresh else self.editing[:-1]
        else:
            ch = Gdk.keyval_to_unicode(k)
            if ch and ch >= 32 and len(self.editing) < 40: self.editing = ("" if fresh else self.editing) + chr(ch)
        self.queue_draw(); return True

    def finish_rename(self):
        if self.editing is not None and self.open_folder is not None and self.editing.strip():
            self.open_folder["folder"] = self.editing.strip(); self.save()
        self.editing = None; self.fresh = False; self.queue_draw()

    # --- doing things
    def activate(self, e):
        if isinstance(e, dict): self.open_folder, self.sel, self.fpage = e, -1, 0; self.queue_draw()
        elif e: self.launch(e)

    def launch(self, k):
        self.close(then=lambda: self.shell.launch(k))

    def context(self, hit, e):
        k = self.under(hit)
        if k is None: return
        m = Gtk.Menu()

        def item(text, fn, m=m):
            i = Gtk.MenuItem(label=text); i.connect("activate", lambda *a: fn()); m.append(i)
        if isinstance(k, dict):
            item("Open", lambda: self.activate(k))
            item("Rename", lambda: (self.activate(k), setattr(self, "editing", k["folder"]), self.animate_cursor()))
            item("Take Everything Out", lambda: self.dissolve(k))
        else:
            item("Open", lambda: self.launch(k))
            pins = self.shell.dock.pinned()
            if k in pins: item("Remove from Dock", lambda: self.shell.dock.save_pins([p for p in pins if p != k]))
            else: item("Keep in Dock", lambda: self.shell.dock.save_pins(pins + [k]))
            app = self.app(k)
            if app and app.get_filename():
                item("Add to Desktop", lambda: add_to_desktop(app.get_filename()))
                item("Edit .desktop File", lambda: self.edit_launcher(app))
            m.append(Gtk.SeparatorMenuItem())
            item("Deselect" if k in self.marked else "Select", lambda: self.mark(k))
            ids = list(self.marked) if k in self.marked else [k]
            holds = next((e for e in self.layout if isinstance(e, dict) and all(i in e["apps"] for i in ids)), None)
            sub = Gtk.Menu(); item("New Folder", lambda: self.to_folder(ids), sub)
            folders = [e for e in self.layout if isinstance(e, dict) and e is not holds]
            if folders: sub.append(Gtk.SeparatorMenuItem())
            for e_ in sorted(folders, key=lambda x: x["folder"].casefold()): item(e_["folder"], lambda e_=e_: self.to_folder(ids, e_), sub)
            i = Gtk.MenuItem(label="Move to Folder" if len(ids) == 1 else "Move %d Programs to Folder" % len(ids)); i.set_submenu(sub); m.append(i)
            if holds: item("Take Out of Folder", lambda: self.out_of_folder(ids))
        m.show_all()
        self.menu = m
        self.pressed = None

        def done(*a):
            self.menu = None
            GLib.idle_add(lambda: self.grab() and False)
        m.connect("deactivate", done)
        m.attach_to_widget(self, None)
        m.popup_at_pointer(e)

    def edit_launcher(self, app):
        """In TextEdit. One that belongs to the system is copied to your own folder first, where it takes its place."""
        try: path = own_launcher(app.get_filename(), app.get_id())
        except OSError as e: self.close(lambda: alert(None, "The file could not be copied.", e.strerror)); return
        self.close(lambda: spawn("cheetah-textedit", path))

    def to_folder(self, ids, into=None):
        """Into a folder that is there, or a new one, which then waits for its name."""
        f = gather(self.layout, ids, into, self.name_for(ids)); self.marked = []; self.save()
        if into is None:
            self.query, self.sel = "", -1
            self.page = self.layout.index(f) // self.per; self.open_folder, self.fpage, self.editing = f, 0, f["folder"]; self.fresh = True
            self.animate(); self.animate_cursor()
        elif self.open_folder and self.open_folder not in self.layout: self.open_folder = None
        self.queue_draw()

    def out_of_folder(self, ids):
        bring_out(self.layout, ids); self.marked = []; self.save()
        if self.open_folder and not any(e is self.open_folder for e in self.layout): self.open_folder = None
        self.queue_draw()

    def dissolve(self, f):
        if f not in self.layout: return
        i = self.layout.index(f)
        self.layout[i:i + 1] = f["apps"]
        if self.open_folder is f: self.open_folder = None
        self.save(); self.queue_draw()
