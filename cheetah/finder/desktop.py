"""The desktop: the picture, the disks, and whatever is in ~/Desktop."""
import json
import os
import random

import cairo

from .. import accents, data_path
from ..config import conf
from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk, Window, spawn, x11
from .actions import Finding
from .canvas import IconView
from .model import Folder, Item, ordered, volumes


def desktop_dir():
    d = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DESKTOP)
    if not d or os.path.realpath(d) == os.path.realpath(GLib.get_home_dir()): d = os.path.join(GLib.get_home_dir(), "Desktop")
    try: os.makedirs(d, exist_ok=True)
    except OSError: pass
    return d


def picture_path():
    p = os.path.expanduser(conf.get("desktop", "wallpaper"))
    if p == "none": return None
    if p and os.path.exists(p): return p
    return data_path("wallpapers", accents.get(conf.get("appearance", "accent")).picture)


PICTURES = (".jpg", ".jpeg", ".png", ".webp", ".svg", ".bmp", ".tif", ".tiff")


def picture_folder():
    """The folder the user keeps desktop pictures in, or None while it is not set or not there."""
    p = os.path.expanduser(conf.get("desktop", "folder"))
    return p if p and os.path.isdir(p) else None


def pictures(folder):
    """The pictures in a folder and the folders in it, some hundreds at most."""
    files = []
    for d, dirs, names in os.walk(folder):
        dirs[:] = sorted(x for x in dirs if not x.startswith("."))[:40]
        files += [os.path.join(d, n) for n in sorted(names) if n.lower().endswith(PICTURES) and not n.startswith(".")]
        if len(files) > 400 or d.count("/") - folder.count("/") > 3: break
    return files[:400]


def next_picture(now):
    """What to show after this one: from the user's folder of pictures, or else from the folder this one is in."""
    chosen = picture_folder(); pics = pictures(chosen) if chosen else []
    if not pics:
        folder = os.path.dirname(now)
        try: pics = sorted(os.path.join(folder, n) for n in os.listdir(folder) if n.lower().endswith(PICTURES) and not n.startswith("."))
        except OSError: return None
    others = [p for p in pics if p != now]
    if not others: return None
    if conf.get("desktop", "random"): return random.choice(others)
    return pics[(pics.index(now) + 1) % len(pics)] if now in pics else pics[0]


def paint_picture(cr, pb, x, y, w, h, mode):
    """fill, fit, stretch, center or tile"""
    pw, ph = pb.get_width(), pb.get_height()
    cr.save(); cr.rectangle(x, y, w, h); cr.clip()
    if mode == "tile":
        Gdk.cairo_set_source_pixbuf(cr, pb, x, y); cr.get_source().set_extend(cairo.EXTEND_REPEAT); cr.paint(); cr.restore(); return
    kx, ky = w / pw, h / ph
    if mode == "fill": kx = ky = max(kx, ky)
    elif mode == "fit": kx = ky = min(kx, ky)
    elif mode == "center": kx = ky = 1
    cr.translate(x + (w - pw * kx) / 2, y + (h - ph * ky) / 2); cr.scale(kx, ky)
    Gdk.cairo_set_source_pixbuf(cr, pb, 0, 0)
    cr.get_source().set_filter(cairo.FILTER_GOOD if kx < 1 else cairo.FILTER_BILINEAR)
    cr.paint(); cr.restore()


class Desktop(Finding, Window):
    is_desktop = True

    def __init__(self, app):
        Window.__init__(self, app, "Desktop", growbox=False)
        self.param_actions()
        self.set_type_hint(Gdk.WindowTypeHint.DESKTOP)
        self.set_decorated(False); self.set_skip_taskbar_hint(True); self.set_skip_pager_hint(True); self.set_accept_focus(True)
        self.get_style_context().add_class("desktop")
        self.dir = desktop_dir()
        self.later, self.busy, self.paper, self.paper_key = (), 0, None, None
        self.view = IconView(self, free=True)
        self.box.pack_start(self.view, True, True, 0)
        self.view.canvas.fixed, self.view.canvas.grid = self.load_positions(), conf.get("desktop", "grid")
        a = Gio.SimpleAction.new_stateful("grid", None, GLib.Variant("b", self.view.canvas.grid))
        a.connect("activate", lambda *x: conf.set("desktop", "grid", not conf.get("desktop", "grid"))); self.add_action(a)
        self.screen_ = self.get_screen()
        self.settling = 0
        for n in ("size-changed", "monitors-changed"): self.screen_.connect(n, lambda *a: self.settle())
        mon = Gio.VolumeMonitor.get()
        for s in ("mount-added", "mount-removed", "volume-added", "volume-removed", "volume-changed"): mon.connect(s, lambda *a: GLib.timeout_add(250, self.refresh))
        conf.watch(self.conf_changed)
        self.changed_at = GLib.get_monotonic_time()
        GLib.timeout_add_seconds(20, self.rotate)
        self.connect("delete-event", lambda *a: True)
        self.connect("key-press-event", self._keys)
        self.connect("realize", lambda w: self.get_window().set_override_redirect(False))
        self.fit()
        self.folder = Folder(GLib.filename_to_uri(self.dir), lambda f: self.refresh())
        self.show_all()
        GLib.timeout_add(900, self.fit)                             # the menu bar and Dock have claimed their space by now

    # --- geometry
    def rotate(self):
        """Change picture every so often: the next one, or one at random."""
        every = conf.get("desktop", "rotate")
        if every <= 0 or GLib.get_monotonic_time() - self.changed_at < every * 1000000: return True
        self.changed_at = GLib.get_monotonic_time()
        now = picture_path()
        if not now: return True
        nxt = next_picture(now)
        if nxt: conf.set("desktop", "wallpaper", nxt)
        return True

    def settle(self, tries=6):
        """Screen changes come in bursts, and GTK forgets a resize that is asked for while another is under way."""
        if self.settling: GLib.source_remove(self.settling)

        def look():
            self.settling = 0
            r, me = self.screen_.get_root_window(), self.get_window()
            self.fit()
            if tries > 0 and me and (me.get_width(), me.get_height()) != (r.get_width(), r.get_height()): self.settle(tries - 1)
            return False
        self.settling = GLib.timeout_add(120 if tries == 6 else 300, look)

    def fit(self):
        scale = self.get_scale_factor()
        r = self.screen_.get_root_window()
        w, h = r.get_width(), r.get_height()
        self.set_size_request(w, h); self.resize(w, h); self.move(0, 0)
        d = Gdk.Display.get_default()
        m = d.get_primary_monitor() or d.get_monitor(0)
        g = m.get_geometry()
        x, y, aw, ah = g.x, g.y + 22, g.width, g.height - 22
        areas = [v // scale for v in x11.get(x11.root, "_GTK_WORKAREAS_D0") or x11.get(x11.root, "_NET_WORKAREA") or []]
        for wx, wy, ww, wh in zip(*[iter(areas)] * 4):              # the Dock's edge, on the main screen
            x0, y0, x1, y1 = max(x, wx), max(y, wy), min(x + aw, wx + ww), min(y + ah, wy + wh)
            if x1 - x0 > 200 and y1 - y0 > 200: x, y, aw, ah = x0, y0, x1 - x0, y1 - y0
        self.view.canvas.area = (x, y, aw, ah)
        self.paper = None
        self.view.canvas.relayout()
        return False

    # --- the picture
    def paint_background(self, cr, w, h):
        scale = self.get_scale_factor()
        key = (picture_path(), conf.get("desktop", "mode"), conf.get("desktop", "color"), w, h, scale)
        if self.paper is None or self.paper_key != key:
            self.paper_key = key
            s = self.get_window().create_similar_surface(cairo.CONTENT_COLOR, w, h)
            c = cairo.Context(s)
            col = Gdk.RGBA(); col.parse(key[2]) or col.parse("#2f5b9d")
            c.set_source_rgb(col.red, col.green, col.blue); c.paint()
            pb = None
            if key[0]:
                try: pb = GdkPixbuf.Pixbuf.new_from_file(key[0]).apply_embedded_orientation()
                except GLib.Error as e: print("desktop picture:", e.message)
            if pb:
                d = Gdk.Display.get_default()
                for n in range(d.get_n_monitors()):
                    g = d.get_monitor(n).get_geometry()
                    paint_picture(c, pb, g.x, g.y, g.width, g.height, key[1])
            self.paper = s
        cr.set_source_surface(self.paper, 0, 0); cr.paint()

    # --- contents
    def place(self): return GLib.filename_to_uri(self.dir)
    def sorting(self): return "name", False
    def icon_size(self): return conf.get("desktop", "icon_size")

    def refresh(self):
        if not self.folder: return False
        items = []
        if conf.get("desktop", "icons"):
            if conf.get("desktop", "show_disks"): items += volumes()
            if conf.get("desktop", "show_home"):
                h = Gio.File.new_for_path(GLib.get_home_dir())
                items.append(Item(h.get_uri(), GLib.get_user_name(), Gio.ThemedIcon.new("user-home"), None, h, kind="Folder"))
            files = self.folder.shown()
            if conf.get("desktop", "hide_desktop_files"): files = [i for i in files if i.is_dir or not i.file.get_basename().endswith(".desktop")]
            items += ordered(files)
            old = self.view.canvas.index
            for n, i in enumerate(items):                           # keep pictures that were already drawn
                if i.uri in old and not i.real: i.cache = self.view.canvas.items[old[i.uri]].cache
        self.view.set_items(items)
        self.adopt_positions()
        self._select_later()
        return False

    dropped = set()                                                 # what was just let go here

    def adopt_positions(self):
        """Once placed, an icon keeps its spot when others come and go."""
        c = self.view.canvas
        for u, (x, y) in list(c.pos.items()):
            if u not in c.fixed: c.put(u, x, y)
        c.settle(self.dropped); self.dropped = set()
        self.save_soon()

    def selection_changed(self):
        if not self.busy: self.busy = GLib.idle_add(self._selected)

    def _selected(self): self.busy = 0; self.update_actions(); self.app.selection_changed(self); return False

    def select_later(self, uris, edit=False): self.later, self.edit_later = tuple(uris), edit; self._select_later()
    edit_later = False

    def _select_later(self):
        hit = [u for u in self.later if u in self.view.canvas.index]
        if not hit: return
        self.later = ()
        self.view.select(hit)
        if self.edit_later:
            self.edit_later = False
            i = self.view.selected()
            if i: GLib.idle_add(lambda: self.view.start_edit(i[0]) and False)

    def drop(self, uris, item, action, at=None, where=None):
        if at and not item:                                         # new things land where they were let go
            c = self.view.canvas
            for n, u in enumerate(uris):
                f = Gio.File.new_for_uri(u)
                new = Gio.File.new_for_path(self.dir).get_child(f.get_basename() or "x").get_uri()
                self.dropped = self.dropped | {new}
                c.fixed[new] = (round(c.area[0] + c.area[2] - (at[0] - c.cw / 2) + (n // 6) * c.cw), round(at[1] - c.area[1] - c.size / 2 + (n % 6) * c.ch))
        Finding.drop(self, uris, item, action, at, where)

    def renamed(self, old, new):
        f = self.view.canvas.fixed
        if old in f: f[new] = f.pop(old)
        self.save_soon(); self.select_later([new])

    def go(self, uri, new=True): self.app.open_folder(uri)
    def navigate(self, back): pass
    def redraw(self): self.view.queue_draw()

    def conf_changed(self):
        c = self.view.canvas; was, c.grid = c.grid, conf.get("desktop", "grid"); self.lookup_action("grid").set_state(GLib.Variant("b", c.grid))
        self.refresh()
        if c.grid and not was: c.settle(); self.save_soon()
        self.view.canvas.queue_draw()
        dock = conf.get("dock", "position"), conf.get("dock", "size"), conf.get("dock", "autohide")
        if dock != self.dock: self.dock = dock; GLib.timeout_add(1200, self.fit)

    dock = None

    # --- positions
    def _file(self): return os.path.join(GLib.get_user_config_dir(), "cheetah", "desktop.json")

    def load_positions(self):
        try:
            with open(self._file()) as f: return {k: (int(v[0]), int(v[1])) for k, v in json.load(f).items()}
        except (OSError, ValueError, TypeError, IndexError): return {}

    def positions_changed(self): self.save_soon()

    _save = 0

    def save_soon(self):
        if not self._save: self._save = GLib.timeout_add(800, self.save)

    def save(self):
        self._save = 0
        c = self.view.canvas
        keep = {u: p for u, p in c.fixed.items() if u in c.index or u in self.folder.items or not u.startswith(GLib.filename_to_uri(self.dir) + "/")}
        c.fixed.clear(); c.fixed.update(keep)
        try:
            os.makedirs(os.path.dirname(self._file()), exist_ok=True)
            with open(self._file() + ".new", "w") as f: json.dump(keep, f)
            os.replace(self._file() + ".new", self._file())
        except OSError as e: print("desktop positions:", e)
        return False

    # --- actions
    def act_close(self): pass
    def act_minimize(self): pass
    def act_zoom(self): pass
    def act_select_all(self): self.view.select_all()
    def act_clean_up(self): self.view.canvas.fixed.clear(); self.view.canvas.relayout(); self.adopt_positions()
    def act_view_options(self):
        from .info import view_options
        view_options(self)
    def act_change_picture(self): spawn("cheetah-preferences", "desktop")

    def act_connect(self):
        from .info import connect_dialog
        connect_dialog(self)

    def act_go_to(self):
        from .info import go_to
        go_to(self)

    def view_entries(self): return [("Clean Up", "win.clean-up"), ("Snap to Grid", "win.grid"), ("Show View Options", "win.view-options"), ("Change Desktop Picture…", "win.change-picture")]

    def _keys(self, w, e):
        if isinstance(self.get_focus(), Gtk.Entry): return False
        if self.quick_key(e): return True
        k, mod = Gdk.keyval_name(e.keyval), e.state & Gtk.accelerator_get_default_mod_mask()
        if k == "Delete" and mod == Gdk.ModifierType.SHIFT_MASK: self.act_delete(); return True
        if k == "Delete" and not mod: self.act_trash(); return True
        return False
