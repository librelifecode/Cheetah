"""Photos: the picture library, with albums and import from cameras, phones and cards."""
import collections
import os
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

import cairo

from .. import photolib
from ..config import conf
from ..finder import images
from ..ui import HELP, WINDOW, App, Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, Window, alert, ask_text, file_dialog, fill_menu, hbox, label, popup, run, scrolled, spawn, vbox

KEYS = "application/x-cheetah-photos"
PHONE_SCHEMES = ("gphoto2", "mtp", "afc")
SMALLEST, LARGEST = 64, 256
KEPT = 600                                    # thumbnails held in memory


def plural(n, word="photo"): return "%d %s%s" % (n, word, "" if n == 1 else "s")


def count_text(names):
    movies = sum(photolib.is_movie(n) for n in names)
    parts = [plural(len(names) - movies)] if len(names) > movies or not movies else []
    return ", ".join(parts + ([plural(movies, "movie")] if movies else []))


def failures(parent, text, failed):
    if failed: alert(parent, text, "\n".join("%s: %s" % f for f in failed[:8]) + ("\nand %d more." % (len(failed) - 8) if len(failed) > 8 else ""))


class Item:
    """What the thumbnailer wants to know about a file."""
    def __init__(self, path, mtime, size):
        self.path, self.mtime, self.size, self.is_dir, self.broken, self.cache = path, int(mtime), size, False, False, {}
        self.uri = GLib.filename_to_uri(path, None)
        self.ctype = Gio.content_type_get_mime_type(Gio.content_type_guess(path, None)[0])


class Shot:
    """One picture on a camera."""
    def __init__(self, gfile, info):
        self.file, self.name, self.size, self.mtime = gfile, info.get_name(), info.get_size(), info.get_attribute_uint64("time::modified")
        self.uri = gfile.get_uri()


class Device:
    def __init__(self, ident, name, root, mount, volume):
        self.id, self.name, self.root, self.mount, self.volume = ident, name, root, mount, volume
        scheme = root.get_uri_scheme() if root else ""
        self.icon = "phone" if scheme in ("mtp", "afc") else "camera-photo" if scheme == "gphoto2" else "media-flash"


class Devices:
    """Cameras, phones and cards that are plugged in.  Without gvfs there simply are none."""
    def __init__(self, changed):
        self.changed, self.list, self.generation, self.cards = changed, [], 0, {}
        self.monitor = Gio.VolumeMonitor.get()
        for s in ("mount-added", "mount-removed", "mount-changed", "volume-added", "volume-removed"): self.monitor.connect(s, lambda *a: self.look())
        self.look()

    def look(self):
        self.generation += 1
        mine, mounts, volumes = self.generation, [], []
        for m in self.monitor.get_mounts():
            if not m.is_shadowed(): mounts.append((m, m.get_name(), m.get_root(), m.get_volume()))
        for v in self.monitor.get_volumes():
            root = v.get_activation_root()
            if not v.get_mount() and root and root.get_uri_scheme() in PHONE_SCHEMES: volumes.append(Device(root.get_uri(), v.get_name(), root, None, v))

        def check():                                               # a slow mount must not stop the window
            out = []
            for m, name, root, volume in mounts:
                if root.get_uri_scheme() in PHONE_SCHEMES or (root.get_uri_scheme() == "file" and root.get_child("DCIM").query_file_type(Gio.FileQueryInfoFlags.NONE, None) == Gio.FileType.DIRECTORY):
                    out.append(Device(root.get_uri(), name, root, m, volume))
            return out

        def done(found, error=None):
            if mine != self.generation: return
            out, seen = [], set()
            for d in (found or []) + volumes:
                if d.id not in seen: seen.add(d.id); out.append(d)
            self.list = out
            self.changed()
        _thread(check, done)


def _thread(work, done):
    """work() off the main loop, then done(result, error) on it."""
    def go():
        try: result, error = work(), None
        except Exception as e:                                      # reported, never silently lost
            result, error = None, e
        GLib.idle_add(lambda: done(result, error) and False)
    threading.Thread(target=go, daemon=True).start()


class Photos(Window):
    @property
    def states(self): return {"sort": conf.get("photos", "sort")}

    def __init__(self, app):
        super().__init__(app, "Photos", 920, 600)
        self.lib = app.lib
        self.source, self.keys, self.shots, self.device, self.query = "all", [], [], None, ""
        self.size = max(SMALLEST, min(LARGEST, conf.get("photos", "size")))
        self.thumbs = collections.OrderedDict()                     # id -> pixbuf or None
        self.items, self.rows, self.icons = {}, {}, {}
        self.save_timer = self.look_timer = 0
        self.busy, self.queue, self.cancel, self.scan_stop = False, [], threading.Event(), threading.Event()
        self.walk_cancel = threading.Event()
        self.device_pool = ThreadPoolExecutor(max_workers=1)        # cameras answer one question at a time

        bar = self.add_toolbar()
        bar.tool("folder-open", "Import", self.act_import, tip="Copy pictures into the library")
        bar.tool("folder-new", "New Album", self.act_new_album)
        self.fav = bar.tool("emblem-favorite", "Favourite", self.act_favourite)
        bar.space()
        self.slider = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, SMALLEST, LARGEST, 16)
        self.slider.set_draw_value(False); self.slider.set_size_request(130, -1); self.slider.set_value(self.size)
        self.slider.connect("value-changed", lambda s: self.resize_thumbs(int(s.get_value())))
        bar.add_widget(self.slider, "Size")
        self.search = Gtk.SearchEntry(placeholder_text="Name, date or album", width_chars=18)
        self.search.connect("search-changed", lambda e: self.search_for(e.get_text()))
        self.search.connect("key-press-event", lambda w, e: e.keyval == Gdk.KEY_Escape and (w.set_text(""), self.grid.grab_focus()) and True)
        bar.add_widget(self.search, "Search")

        self.side = Gtk.ListBox(selection_mode=Gtk.SelectionMode.BROWSE)
        self.side.connect("row-selected", self.row_selected)
        self.side.connect("button-press-event", self.side_press)

        self.model = Gtk.ListStore(str, GdkPixbuf.Pixbuf, str)       # id, picture, tooltip
        self.grid = Gtk.IconView(model=self.model, pixbuf_column=1, tooltip_column=2, selection_mode=Gtk.SelectionMode.MULTIPLE, margin=10, row_spacing=4, column_spacing=4, item_padding=4)
        self.grid.connect("selection-changed", lambda *a: self.update_status())
        self.grid.connect("item-activated", lambda g, p: self.open_item(self.model[p][0]))
        self.grid.connect("button-press-event", self.grid_press)
        self.grid.connect("key-press-event", self.grid_key)
        self.grid.enable_model_drag_source(Gdk.ModifierType.BUTTON1_MASK, [Gtk.TargetEntry.new(KEYS, Gtk.TargetFlags.SAME_APP, 0), Gtk.TargetEntry.new("text/uri-list", 0, 1)], Gdk.DragAction.COPY)
        self.grid.connect("drag-data-get", self.drag_get)
        self.sw = scrolled(self.grid, h=Gtk.PolicyType.NEVER)
        for adj in (self.sw.get_vadjustment(),):
            adj.connect("value-changed", lambda *a: self.look_soon())
            adj.connect("changed", lambda *a: self.look_soon())

        self.empty_title, self.empty_text = label("", "title-2", x=.5), label("", x=.5, wrap=True, max_width_chars=44, justify=Gtk.Justification.CENTER)
        empty = vbox(self.empty_title, self.empty_text, spacing=10, valign=Gtk.Align.CENTER, halign=Gtk.Align.CENTER, margin=30)
        self.stack = Gtk.Stack()
        self.stack.add_named(self.sw, "grid"); self.stack.add_named(empty, "empty")

        self.delete_after = Gtk.CheckButton(label="Delete from the device after importing", active=conf.get("photos", "after_import") == "delete")
        self.delete_after.connect("toggled", lambda b: conf.set("photos", "after_import", "delete" if b.get_active() else "keep"))
        self.import_selected = Gtk.Button(label="Import Selected"); self.import_selected.connect("clicked", lambda b: self.import_device(True))
        self.import_all = Gtk.Button(label="Import All"); self.import_all.connect("clicked", lambda b: self.import_device(False))
        self.device_bar = hbox(self.delete_after, None, self.import_selected, self.import_all, margin=6)

        self.progress = Gtk.ProgressBar(show_text=True, ellipsize=Pango.EllipsizeMode.MIDDLE, valign=Gtk.Align.CENTER)
        stop = Gtk.Button(label="Cancel"); stop.connect("clicked", lambda b: self.cancel.set())
        self.progress_bar = hbox((self.progress,), stop, margin=6)

        right = vbox((self.stack,), self.device_bar, self.progress_bar, spacing=0)
        side = scrolled(self.side, h=Gtk.PolicyType.NEVER, frame=True)
        side.set_size_request(170, -1)
        panes = Gtk.Paned()
        panes.pack1(side, False, False); panes.pack2(right, True, False)
        self.box.pack_start(panes, True, True, 0)
        self.status = label("", "aqua-small", x=.5)
        self.status.set_margin_top(3); self.status.set_margin_bottom(3)
        self.box.pack_start(self.status, False, False, 0)
        for w in (self.device_bar, self.progress_bar): w.show_all(); w.hide(); w.set_no_show_all(True)

        a = Gio.SimpleAction.new("add-to", GLib.VariantType("s"))
        a.connect("activate", lambda a, p: self.add_to(p.get_string()))
        self.add_action(a)
        self.drop_target(self.box, None)
        self.connect("destroy", lambda *a: self.gone())
        self.devices = None
        self.fill_side()
        self.devices = Devices(self.devices_changed)
        self.refresh()
        self.show_all()
        self.grid.grab_focus()
        self.start_scan()

    # --- the source list
    def fill_side(self):
        for c in self.side.get_children(): c.destroy()
        self.rows = {}

        def heading(text):
            l = label(text, "aqua-strong"); l.set_margin_start(8); l.set_margin_top(8); l.set_margin_bottom(2)
            r = Gtk.ListBoxRow(selectable=False, activatable=False); r.add(l); r.source = None
            self.side.add(r)

        def row(source, text, icon, tip=None):
            pic = Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.MENU); pic.set_pixel_size(16)
            l = label(text); l.set_ellipsize(Pango.EllipsizeMode.END)
            h = hbox(pic, (l,), spacing=6); h.set_margin_start(14); h.set_margin_end(6); h.set_margin_top(2); h.set_margin_bottom(2)
            r = Gtk.ListBoxRow(); r.add(h); r.source = source
            if tip: r.set_tooltip_text(tip)
            self.side.add(r); self.rows[source] = r
            return r

        heading("Library")
        row("all", "All Photos", "image-x-generic"); row("favourites", "Favourites", "emblem-favorite"); row("last", "Last Import", "cheetah-clock")
        if self.devices and self.devices.list:
            heading("Devices")
            for d in self.devices.list: row(("device", d.id), d.name, d.icon, d.name)
        heading("Albums")
        for n in self.lib.albums: self.drop_target(row(("album", n), n, "folder", n), n)
        self.side.show_all()
        if self.source not in self.rows: self.source = "all"
        self.side.select_row(self.rows[self.source])
        self.fill_album_menu()

    def fill_album_menu(self):
        fill_menu(self.app.album_menu, [(n.replace("_", "__"), "win.add-to::" + n) for n in self.lib.albums] or [("No Albums Yet", "win.no-albums")])

    def row_selected(self, box, row):
        if row is None or row.source is None or row.source == self.source: return
        self.show_source(row.source)

    def show_source(self, source):
        self.walk_cancel.set()
        self.source, self.shots, self.device = source, [], None
        if source in self.rows and self.side.get_selected_row() is not self.rows[source]: self.side.select_row(self.rows[source])
        if isinstance(source, tuple) and source[0] == "device": self.open_device(source[1])
        self.thumbs.clear() if self.device else None
        self.refresh()
        self.sw.get_vadjustment().set_value(0)

    def side_press(self, w, e):
        row = self.side.get_row_at_y(int(e.y))
        if e.button != 3 or not row or not isinstance(row.source, tuple) or row.source[0] != "album": return False
        self.side.select_row(row)
        popup(self.side, [("Rename Album…", "win.rename-album"), ("Delete Album…", "win.delete-album")], e)
        return True

    # --- the grid
    def refresh(self):
        chosen = set(self.selected())
        if self.device:
            words = self.query.casefold().split()
            self.keys = [u for u, s in self.shown_shots.items() if all(w in s.name.casefold() for w in words)]
        elif isinstance(self.source, tuple) and self.source[0] == "device": self.keys = []
        else: self.keys = self.lib.select(self.source, conf.get("photos", "sort"), self.query)
        top = self.sw.get_vadjustment().get_value()
        self.grid.set_model(None)
        self.model.clear()
        self.known = self.lib.known() if self.device else set()
        for k in self.keys: self.model.append([k, self.picture(k), self.tip(k)])
        self.grid.set_model(self.model)
        self.grid.set_item_width(self.size)
        self.paths = {k: i for i, k in enumerate(self.keys)}
        for k in chosen:
            if k in self.paths: self.grid.select_path(Gtk.TreePath(self.paths[k]))
        self.sw.get_vadjustment().set_value(top)
        if not self.keys: self.say_empty()
        self.stack.set_visible_child_name("grid" if self.keys else "empty")
        on_device = isinstance(self.source, tuple) and self.source[0] == "device"
        self.device_bar.set_visible(on_device)
        self.update_status()
        self.look_soon()

    def say_empty(self):
        s = self.source
        if self.query: t = ("Nothing Found", "No photo here matches “%s”." % self.query)
        elif isinstance(s, tuple) and s[0] == "device":
            t = ("Reading the Device…", "Unlock a phone and allow access if it asks.") if self.reading else ("No Photos", "No pictures were found in the DCIM folder of this device.")
        elif not self.lib.photos: t = ("No Photos Yet", "Drop pictures or folders here, or choose File › Import.\nA camera, phone or memory card appears at the left when you plug it in.")
        elif s == "favourites": t = ("No Favourites", "Select a photo and click Favourite.")
        elif s == "last": t = ("Nothing Imported Lately", "The photos you import next appear here.")
        else: t = ("This Album is Empty", "Drag photos onto its name at the left, or choose Album › Add to Album.")
        self.empty_title.set_text(t[0]); self.empty_text.set_text(t[1])

    def tip(self, k):
        if self.device:
            s = self.shown_shots[k]
            return GLib.markup_escape_text(s.name + ("\nAlready imported" if (s.name.casefold(), s.size) in self.known else ""))
        p = self.lib.photos.get(k, {})
        return GLib.markup_escape_text("%s\n%s" % (os.path.basename(k), p.get("date", "").replace("T", " ")))

    def picture(self, k):
        """The cell for a photo: its thumbnail if it has arrived, else a plain icon. Always the same size."""
        size = self.size
        pb = self.thumbs.get(k)
        name = self.shown_shots[k].name if self.device else k
        movie = photolib.is_movie(name)
        p = {} if self.device else self.lib.photos.get(k, {})
        done = bool(self.device) and (name.casefold(), self.shown_shots[k].size) in self.known
        fav, turn = bool(p.get("favourite")), p.get("rotate", 0)
        if pb is None and (size, movie, fav, done) in self.icons: return self.icons[(size, movie, fav, done)]
        s = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
        cr = cairo.Context(s)
        if pb is not None:
            if turn: pb = pb.rotate_simple({90: GdkPixbuf.PixbufRotation.CLOCKWISE, 180: GdkPixbuf.PixbufRotation.UPSIDEDOWN, 270: GdkPixbuf.PixbufRotation.COUNTERCLOCKWISE}[turn])
            f = min((size - 4) / pb.get_width(), (size - 4) / pb.get_height())
            w, h = max(1, pb.get_width() * f), max(1, pb.get_height() * f)
            x, y = round((size - w) / 2), round((size - h) / 2)
            cr.set_source_rgba(0, 0, 0, .3); cr.rectangle(x, y + 1, w + 1, h + 1); cr.fill()
            cr.save(); cr.translate(x, y); cr.scale(w / pb.get_width(), h / pb.get_height())
            Gdk.cairo_set_source_pixbuf(cr, pb, 0, 0); cr.paint_with_alpha(.45 if done else 1); cr.restore()
        else:
            x, y, w, h = 4, 4, size - 8, size - 8
            icon = Gtk.IconTheme.get_default().lookup_icon("video-x-generic" if movie else "image-x-generic", size * 2 // 3, Gtk.IconLookupFlags.FORCE_SIZE)
            if icon:
                try:
                    Gdk.cairo_set_source_pixbuf(cr, icon.load_icon(), size // 6, size // 6); cr.paint_with_alpha(.45 if done else 1)
                except GLib.Error: pass
        if movie and pb is not None:                                  # a play mark
            cr.set_source_rgba(0, 0, 0, .55); cr.arc(x + 12, y + h - 12, 8, 0, 6.3); cr.fill()
            cr.set_source_rgb(1, 1, 1); cr.move_to(x + 9.5, y + h - 16); cr.line_to(x + 16.5, y + h - 12); cr.line_to(x + 9.5, y + h - 8); cr.fill()
        if fav: self.badge(cr, x + w - 11, y + h - 11, (.93, .25, .35), ((-4, -1), (-2, -3.5), (0, -1.5), (2, -3.5), (4, -1), (0, 4)), True)
        if done: self.badge(cr, x + w - 11, y + h - 11, (.2, .6, .25), ((-4, 0), (-1, 3), (4, -3)), False)
        out = Gdk.pixbuf_get_from_surface(s, 0, 0, size, size)
        if pb is None: self.icons[(size, movie, fav, done)] = out
        return out

    def badge(self, cr, x, y, colour, points, filled):
        cr.set_source_rgb(*colour); cr.arc(x, y, 8.5, 0, 6.3); cr.fill()
        cr.set_source_rgb(1, 1, 1); cr.set_line_width(2)
        cr.move_to(x + points[0][0], y + points[0][1])
        for a, b in points[1:]: cr.line_to(x + a, y + b)
        if filled: cr.close_path(); cr.fill()
        else: cr.stroke()

    def redraw(self, k):
        i = self.paths.get(k)
        if i is not None and i < len(self.model): self.model[i][1] = self.picture(k)

    def resize_thumbs(self, size):
        if size == self.size: return
        self.size = size
        conf.set("photos", "size", size)
        self.icons.clear()
        self.refresh()

    def look_soon(self):
        if not self.look_timer: self.look_timer = GLib.timeout_add(60, self.look)

    def look(self):
        """Ask for the thumbnails of what is on screen, and a little beyond."""
        self.look_timer = 0
        span = self.grid.get_visible_range()
        if not self.keys: return False
        if not span: first, last = 0, 40
        else: first, last = span[0].get_indices()[0], span[1].get_indices()[0]
        for i in range(max(0, first - 8), min(len(self.keys), last + 24)): self.want(self.keys[i])
        return False

    def keep(self, k, pb):
        self.thumbs[k] = pb
        self.thumbs.move_to_end(k)
        while len(self.thumbs) > KEPT:
            old = self.thumbs.popitem(last=False)[0]
            self.items.pop(old, None); self.redraw(old)
        self.redraw(k)

    def want(self, k):
        if k in self.thumbs: self.thumbs.move_to_end(k); return
        if self.device:
            shot = self.shown_shots[k]
            path = shot.file.get_path() if shot.file.get_uri_scheme() == "file" else None
            if not path:                                        # asked for again later if the camera is busy now
                if not self.busy: self.thumbs[k] = None; self.device_pool.submit(self.device_thumb, k, shot)
                return
        else: path = self.lib.path(k)
        item = self.items.get(k)
        if item is None:
            try: st = os.stat(path)
            except OSError: return
            item = self.items[k] = Item(path, st.st_mtime, st.st_size)

        def ready():
            if item.cache.get("thumb") is not None and self.items.get(k) is item: self.keep(k, item.cache["thumb"])
        pb = images.thumbnail(item, 256, ready)
        if pb is not None: self.keep(k, pb)

    def device_thumb(self, k, shot):
        """On the camera's own thread: the small picture inside the file, or gvfs's preview."""
        pb = None
        try:
            if not photolib.is_movie(shot.name):
                stream = shot.file.read(None)
                head = stream.read_bytes(192 * 1024, None).get_data()
                stream.close(None)
                date, turn, small = photolib.exif_bytes(head)
                if small:
                    loader = GdkPixbuf.PixbufLoader()
                    loader.write(small); loader.close()
                    pb = loader.get_pixbuf()
                    turns = {3: 180, 6: 270, 8: 90}
                    if turn in turns: pb = pb.rotate_simple(GdkPixbuf.PixbufRotation(turns[turn]))
            if pb is None:
                icon = shot.file.query_info("preview::icon", Gio.FileQueryInfoFlags.NONE, None).get_attribute_object("preview::icon")
                if icon: pb = GdkPixbuf.Pixbuf.new_from_stream_at_scale(icon.load(256, None)[0], 256, 256, True, None).apply_embedded_orientation()
        except GLib.Error: pass
        if pb is not None: GLib.idle_add(lambda: k in self.paths and self.device and self.keep(k, pb) and False)

    def selected(self):
        if not hasattr(self, "keys") or self.grid.get_model() is None: return []
        return [self.model[p][0] for p in sorted(self.grid.get_selected_items(), key=lambda p: p.get_indices()) if p.get_indices()[0] < len(self.model)]

    def mine(self):
        """The selected library photos; none while a camera is shown."""
        return [] if isinstance(self.source, tuple) and self.source[0] == "device" else self.selected()

    def update_status(self):
        chosen = self.selected()
        text = count_text([self.shown_shots[k].name for k in self.keys] if self.device else self.keys)
        if chosen: text += ", %d selected" % len(chosen)
        if self.reading: text = "Reading… " + text
        self.status.set_text(text)
        mine = self.mine()
        album = isinstance(self.source, tuple) and self.source[0] == "album"
        for names, on in ((("open", "favourite", "rotate-left", "rotate-right", "trash", "export", "reveal", "add-to"), bool(mine)), (("remove-from-album",), album and bool(mine)), (("rename-album", "delete-album"), album)):
            for n in names: self.enable(n, on)
        self.fav.set_sensitive(bool(mine))
        self.import_selected.set_sensitive(bool(chosen) and not self.busy)
        self.import_all.set_sensitive(bool(self.shots) and not self.busy)

    def search_for(self, text):
        self.query = text.strip()
        self.refresh()

    def grid_press(self, w, e):
        if e.button != 3: return False
        p = self.grid.get_path_at_pos(int(e.x), int(e.y))
        if p and not self.grid.path_is_selected(p): self.grid.unselect_all(); self.grid.select_path(p)
        self.grid.grab_focus()
        if not p: return True
        if self.device: popup(self.grid, [("Import", "win.import-these")], e); return True
        albums = [(n.replace("_", "__"), "win.add-to::" + n) for n in self.lib.albums] + [None, ("New Album…", "win.new-album")]
        spec = [("Open", "win.open"), ("Show in Finder", "win.reveal"), None, ("Favourite", "win.favourite"), ("Rotate Left", "win.rotate-left"), ("Rotate Right", "win.rotate-right"), None, ("Add to Album", albums)]
        if isinstance(self.source, tuple): spec.append(("Remove from Album", "win.remove-from-album"))
        popup(self.grid, spec + [None, ("Export Originals…", "win.export"), ("Move to Trash", "win.trash")], e)
        return True

    def grid_key(self, w, e):
        if e.keyval in (Gdk.KEY_Delete, Gdk.KEY_KP_Delete) and self.mine():
            self.act_remove_from_album() if isinstance(self.source, tuple) else self.act_trash()
            return True
        if e.keyval == Gdk.KEY_space: self.act_slideshow(); return True
        return False

    # --- drag and drop
    def drag_get(self, w, context, data, info, time_):
        chosen = self.mine()
        if info == 0: data.set(data.get_target(), 8, "\n".join(chosen).encode())
        else: data.set_uris([GLib.filename_to_uri(self.lib.path(k), None) for k in chosen])

    def drop_target(self, widget, album):
        widget.drag_dest_set(Gtk.DestDefaults.ALL, [Gtk.TargetEntry.new(KEYS, Gtk.TargetFlags.SAME_APP, 0), Gtk.TargetEntry.new("text/uri-list", 0, 1)], Gdk.DragAction.COPY)

        def got(w, context, x, y, data, info, time_):
            if info == 0:
                if album is not None: self.add_to(album, (data.get_data() or b"").decode().split("\n"))
            elif Gtk.drag_get_source_widget(context) is not self.grid: self.import_uris([Gio.File.new_for_uri(u) for u in data.get_uris()], album)
        widget.connect("drag-data-received", got)

    # --- saving and scanning
    def touch(self):
        if not self.save_timer: self.save_timer = GLib.timeout_add(600, self.save)

    def save(self):
        self.save_timer = 0
        try: self.lib.save()
        except OSError as e: alert(self, "The library could not be saved.", e.strerror)
        return False

    def start_scan(self):
        self.busy = True
        if self.lib.damaged: alert(self, "The library’s list could not be read.", "It was kept as %s and is being rebuilt from the pictures. Albums and favourites are in the old file." % os.path.basename(self.lib.damaged))
        if self.lib.readonly: alert(self, "The library cannot be written.", "library.json could not be read, or a newer version of Photos made it. Changes will not be saved.")

        def done(_r, error):
            self.busy = False
            if error: alert(self, "The library could not be checked.", str(error))
            self.save()
            self.items.clear(); self.thumbs.clear()
            self.fill_side(); self.refresh(); self.next_import()
        _thread(lambda: self.lib.scan(self.scan_stop.is_set), done)

    def gone(self):
        self.cancel.set(); self.walk_cancel.set(); self.scan_stop.set()
        if self.save_timer: GLib.source_remove(self.save_timer); self.save_timer = 0
        try: self.lib.save()
        except OSError as e: print("photos: could not save:", e, file=sys.stderr)
        self.app.win = None

    # --- import
    def import_uris(self, files, album=None):
        """Files or folders, from a dialog, a drop or the command line."""
        self.queue.append(dict(files=files, album=album, delete=False, device=None))
        self.next_import()

    def import_device(self, only_selected):
        if not self.device: return
        chosen = self.selected() if only_selected else list(self.shown_shots)
        files = [self.shown_shots[k].file for k in chosen]
        if files:
            self.queue.append(dict(files=files, album=None, delete=self.delete_after.get_active(), device=self.device.name))
            self.next_import()

    def next_import(self):
        if self.busy or not self.queue: return
        job = self.queue.pop(0)
        self.busy = True
        self.cancel.clear()
        self.progress.set_fraction(0); self.progress.set_text("Looking for pictures…"); self.progress_bar.show()
        self.update_status()
        last = [0]

        def progress(n, total, name):
            now = GLib.get_monotonic_time()
            if now - last[0] < 80000 and n < total: return
            last[0] = now
            GLib.idle_add(lambda: (self.progress.set_fraction(n / max(1, total)), self.progress.set_text("Importing %d of %d: %s" % (min(n + 1, total), total, name))) and False)

        def work():
            errors, files = [], []
            for f in job["files"]:
                found = [g for g, i in photolib.walk(f, self.cancel.is_set, errors)]
                if not found and not f.query_exists(None): errors.append((f.get_basename(), "It could not be found."))
                files += found
            report = self.lib.import_files(files, job["album"], self.cancel.is_set, progress)
            report.failed = errors + report.failed
            report.cancelled = report.cancelled or self.cancel.is_set()
            return report

        def done(r, error):
            self.busy = False
            self.progress_bar.hide()
            if error: alert(self, "The import failed.", str(error)); self.next_import(); return
            self.fill_side()
            self.refresh()
            summary = "%s imported" % count_text(r.added) if r.added else "Nothing new was imported"
            if r.duplicates: summary += ", %d already in the library" % r.duplicates
            self.status.set_text(("Cancelled. " if r.cancelled else "") + summary + ".")
            failures(self, "Some files could not be imported.", r.failed)
            if job["delete"] and r.verified and not r.cancelled: self.ask_delete(job["device"], r.verified)
            self.next_import()
        _thread(work, done)

    def ask_delete(self, name, verified):
        def go(b):
            if b != "Delete": return
            self.busy = True
            self.progress.set_text("Deleting from %s…" % name); self.progress.pulse(); self.progress_bar.show(); self.cancel.clear()

            def done(result, error):
                self.busy = False
                self.progress_bar.hide()
                if error: alert(self, "The pictures could not be deleted.", str(error))
                else: failures(self, "Some files could not be deleted from the device.", result[1])
                if self.device: self.open_device(self.device.id); self.refresh()
                self.next_import()
            _thread(lambda: self.lib.delete_sources(verified, self.cancel.is_set), done)
        alert(self, "Delete %s from “%s”?" % (plural(len(verified), "item"), name), "The copies in the library have been checked. Deleting from the device cannot be undone.", ("Keep", "Delete"), go, default="Keep")

    # --- devices
    reading = False
    shown_shots = {}

    def devices_changed(self):
        self.fill_side()
        if isinstance(self.source, tuple) and self.source[0] == "device":
            if not any(d.id == self.source[1] for d in self.devices.list): self.show_source("all")
        if self.app.wanted: self.app.show_wanted()

    def open_device(self, ident):
        self.walk_cancel.set()
        self.walk_cancel = cancel = threading.Event()
        d = next((d for d in self.devices.list if d.id == ident), None)
        self.shots, self.shown_shots, self.thumbs = [], {}, collections.OrderedDict()
        if d is None: return
        self.device, self.reading = d, True
        if d.mount is None:
            def mounted(volume, result):
                try: volume.mount_finish(result)
                except GLib.Error as e:
                    self.reading = False
                    if not cancel.is_set(): self.refresh()
                    if not e.matches(Gio.io_error_quark(), Gio.IOErrorEnum.FAILED_HANDLED): alert(self, "“%s” could not be opened." % d.name, e.message)
                    return
                d.mount = volume.get_mount()
                if d.mount: d.root = d.mount.get_root()
                if not cancel.is_set() and d.mount: self.read_device(d, cancel)
            d.volume.mount(Gio.MountMountFlags.NONE, Gtk.MountOperation(parent=self), None, mounted)
        else: self.read_device(d, cancel)

    def read_device(self, d, cancel):
        def work():
            found = []
            for folder in photolib.camera_folders(d.root, cancel.is_set): found += [Shot(g, i) for g, i in photolib.walk(folder, cancel.is_set)]
            return found

        def done(found, error):
            if cancel.is_set() or self.device is not d: return
            self.reading = False
            if error: alert(self, "“%s” could not be read." % d.name, str(error))
            self.shots = sorted(found or [], key=lambda s: (s.mtime, s.name))
            self.shown_shots = {s.uri: s for s in self.shots}
            self.refresh()
        _thread(work, done)

    # --- actions
    def act_import(self):
        def go(response, d):
            names = d.get_filenames()
            d.destroy()
            if response == Gtk.ResponseType.OK and names: self.import_uris([Gio.File.new_for_path(n) for n in names])
            elif response == 1: file_dialog(self, folders=True, title="Import a Folder", done=lambda p: self.import_uris([Gio.File.new_for_path(p)]))
        d = Gtk.FileChooserDialog(title="Import", transient_for=self, modal=True, action=Gtk.FileChooserAction.OPEN, select_multiple=True)
        d.add_button("Import a Folder…", 1); d.add_button("Cancel", Gtk.ResponseType.CANCEL)
        ok = d.add_button("Import", Gtk.ResponseType.OK); ok.get_style_context().add_class("default")
        d.set_default_response(Gtk.ResponseType.OK); d.set_default_size(640, 420)
        f = Gtk.FileFilter(); f.set_name("Pictures and Movies")
        for e in sorted(photolib.PICTURES | photolib.MOVIES): f.add_pattern("*" + e); f.add_pattern("*" + e.upper())
        d.add_filter(f)
        d.connect("response", lambda w, r: go(r, w))
        d.show_all()

    def act_import_these(self): self.import_device(True)

    def open_item(self, k):
        if self.device:
            self.grid.unselect_all(); self.grid.select_path(Gtk.TreePath(self.paths[k])); self.import_device(True); return
        program = "cheetah-player" if photolib.is_movie(k) else "cheetah-preview"
        if not spawn(program, self.lib.path(k)): alert(self, "“%s” could not be opened." % os.path.basename(k))

    def act_open(self):
        for k in self.mine()[:10]: self.open_item(k)

    def act_reveal(self):
        if self.mine(): spawn("cheetah-finder", "--reveal", self.lib.path(self.mine()[0]))

    def act_favourite(self):
        chosen = self.mine()
        if not chosen: return
        on = not all(self.lib.photos[k].get("favourite") for k in chosen)
        self.lib.set_favourite(chosen, on); self.touch()
        if self.source == "favourites": self.refresh()
        else:
            for k in chosen: self.redraw(k)

    def rotate(self, by):
        chosen = self.mine()
        if not chosen: return
        self.lib.rotate(chosen, by); self.touch()
        for k in chosen: self.redraw(k)
        self.status.set_text("Turned in Photos only; the original file is unchanged.")

    def act_rotate_left(self): self.rotate(270)
    def act_rotate_right(self): self.rotate(90)

    def act_trash(self):
        chosen = self.mine()
        if not chosen: return

        def go(b):
            if b != "Move to Trash": return
            failed = self.lib.trash(chosen); self.touch(); self.refresh()
            failures(self, "Some photos could not be moved to the Trash.", failed)
        alert(self, "Move %s to the Trash?" % plural(len(chosen), "item"), "They are removed from the library and all albums.", ("Cancel", "Move to Trash"), go, default="Cancel")

    def act_export(self):
        chosen = self.mine()
        if not chosen: return

        def go(folder):
            def done(failed, error):
                self.status.set_text("%s exported." % plural(len(chosen) - len(failed or []), "item"))
                failures(self, "Some photos could not be exported.", failed or ([("Export", str(error))] if error else []))
            _thread(lambda: self.lib.export(chosen, folder), done)
        file_dialog(self, folders=True, title="Export Originals", done=go)

    def current_album(self): return self.source[1] if isinstance(self.source, tuple) and self.source[0] == "album" else None

    def add_to(self, name, keys=None):
        self.lib.add_to_album(name, self.mine() if keys is None else keys); self.touch()
        if self.current_album() == name: self.refresh()

    def act_new_album(self):
        chosen = self.mine()

        def done(text):
            name = self.lib.new_album(text)
            self.lib.add_to_album(name, chosen); self.touch()
            self.source = ("album", name)
            self.walk_cancel.set(); self.device, self.reading = None, False
            self.fill_side(); self.refresh()
        ask_text(self, "Name of the new album:", "Untitled Album", "Create", done, detail="The %s selected will be put in it." % plural(len(chosen)) if chosen else "")

    def act_rename_album(self):
        old = self.current_album()
        if old is None: return

        def done(text):
            new = self.lib.rename_album(old, text)
            if new == old and text.strip() != old: alert(self, "The album could not be renamed.", "Choose a name that no other album has.")
            self.source = ("album", new); self.touch(); self.fill_side()
        ask_text(self, "Rename the album:", old, "Rename", done)

    def act_delete_album(self):
        name = self.current_album()
        if name is None: return

        def go(b):
            if b != "Delete": return
            self.lib.delete_album(name); self.touch()
            self.fill_side(); self.show_source("all")
        alert(self, "Delete the album “%s”?" % name, "The photos stay in the library.", ("Cancel", "Delete"), go, default="Cancel")

    def act_remove_from_album(self):
        name = self.current_album()
        if name is not None and self.mine(): self.lib.remove_from_album(name, self.mine()); self.touch(); self.refresh()

    def act_sort(self, how): conf.set("photos", "sort", how); self.refresh()
    def act_bigger(self): self.slider.set_value(self.size + 32)
    def act_smaller(self): self.slider.set_value(self.size - 32)
    def act_find(self): self.search.grab_focus()

    def act_select_all(self):
        if isinstance(self.get_focus(), Gtk.Editable): self.get_focus().select_region(0, -1)
        else: self.grid.select_all(); self.grid.grab_focus()

    def act_slideshow(self):
        if isinstance(self.source, tuple) and self.source[0] == "device": return
        chosen = self.selected()
        keys = chosen if len(chosen) > 1 else self.keys
        keys = [k for k in keys if not photolib.is_movie(k)]
        if not keys: return
        start = keys.index(chosen[0]) if len(chosen) == 1 and chosen[0] in keys else 0
        Slideshow(self, [(self.lib.path(k), self.lib.photos[k].get("rotate", 0)) for k in keys], start)


class Slideshow(Gtk.Window):
    def __init__(self, parent, pictures, start=0):
        super().__init__(title="Slideshow", transient_for=parent, modal=True)
        self.pictures, self.i, self.pb, self.paused, self.timer, self.wanted = pictures, start, None, False, 0, 0
        self.area = Gtk.DrawingArea()
        self.area.connect("draw", self.draw)
        self.add(self.area)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.connect("key-press-event", self.key)
        self.connect("button-press-event", lambda w, e: self.step(1) if e.button == 1 else self.destroy())
        self.connect("destroy", lambda *a: self.stop())
        self.set_default_size(800, 600)
        self.fullscreen()
        self.show_all()
        self.load()

    def stop(self):
        if self.timer: GLib.source_remove(self.timer); self.timer = 0

    def restart(self):
        self.stop()
        if not self.paused: self.timer = GLib.timeout_add_seconds(4, self.tick)

    def tick(self):
        self.timer = 0
        self.step(1)
        return False

    def step(self, by):
        self.i = (self.i + by) % len(self.pictures)
        self.load()

    def load(self):
        self.stop()
        self.wanted += 1
        mine, (path, turn) = self.wanted, self.pictures[self.i]
        screen = self.get_screen()
        limit = max(screen.get_width(), screen.get_height())

        def work():
            pb = GdkPixbuf.Pixbuf.new_from_file_at_size(path, limit, limit).apply_embedded_orientation()
            return pb.rotate_simple(GdkPixbuf.PixbufRotation((360 - turn) % 360)) if turn else pb

        def done(pb, error):
            if mine != self.wanted or not self.get_window(): return
            self.pb = pb
            self.area.queue_draw()
            self.restart()
        _thread(work, done)

    def draw(self, w, cr):
        width, height = w.get_allocated_width(), w.get_allocated_height()
        cr.set_source_rgb(0, 0, 0); cr.paint()
        if self.pb:
            f = min(width / self.pb.get_width(), height / self.pb.get_height())
            cr.save()
            cr.translate((width - self.pb.get_width() * f) / 2, (height - self.pb.get_height() * f) / 2); cr.scale(f, f)
            Gdk.cairo_set_source_pixbuf(cr, self.pb, 0, 0); cr.paint()
            cr.restore()
        text = None if self.pb else "This picture cannot be shown."
        if self.paused: text = "Paused"
        if text:
            cr.set_source_rgba(1, 1, 1, .85); cr.set_font_size(18)
            cr.move_to((width - cr.text_extents(text).width) / 2, height - 30); cr.show_text(text)

    def key(self, w, e):
        k = e.keyval
        if k in (Gdk.KEY_Escape, Gdk.KEY_q): self.destroy()
        elif k in (Gdk.KEY_Right, Gdk.KEY_Down, Gdk.KEY_Page_Down): self.step(1)
        elif k in (Gdk.KEY_Left, Gdk.KEY_Up, Gdk.KEY_Page_Up): self.step(-1)
        elif k == Gdk.KEY_space: self.paused = not self.paused; self.restart(); self.area.queue_draw()
        else: return False
        return True


class PhotosApp(App):
    ident, name, icon, blurb = "org.cheetah.Photos", "Photos", "cheetah-photos", "Your pictures, in albums."
    help_topic = "apps"

    def __init__(self):
        super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.win, self.lib, self.wanted = None, None, None
        self.album_menu = Gio.Menu()

    def menus(self):
        return [("File", [("Import…", "win.import", "<Primary>i"), ("Export Originals…", "win.export", "<Primary>e"), ("Show in Finder", "win.reveal"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Select All", "win.select-all", "<Primary>a"), None, ("Find", "win.find", "<Primary>f")]),
                ("Photo", [("Open", "win.open", "<Primary>o"), ("Favourite", "win.favourite", "<Primary>d"), None, ("Rotate Left", "win.rotate-left", "<Primary>l"), ("Rotate Right", "win.rotate-right", "<Primary>r"), None, ("Move to Trash", "win.trash")]),
                ("Album", [("New Album…", "win.new-album", "<Primary>n"), ("Add to Album", self.album_menu), ("Remove from Album", "win.remove-from-album"), None, ("Rename Album…", "win.rename-album"), ("Delete Album…", "win.delete-album")]),
                ("View", [("Sort by", [("Date Taken", "win.sort::taken"), ("Name", "win.sort::name"), ("Date Added", "win.sort::added")]), None, ("Bigger Thumbnails", "win.bigger", "<Primary>plus"), ("Smaller Thumbnails", "win.smaller", "<Primary>minus"), None, ("Start Slideshow", "win.slideshow", "F5"), ("Show or Hide Toolbar", "win.toggle-toolbar")]), WINDOW, HELP]

    def do_activate(self):
        if self.win is None:
            self.lib = photolib.Library(conf.get("photos", "library") or None)
            self.win = Photos(self)
        self.win.present()

    def do_command_line(self, cl):
        self.activate()
        files = [cl.create_file_for_arg(a) for a in cl.get_arguments()[1:] if not a.startswith("--")]
        if not files: return 0
        # a camera plugged in opens Photos with its address: show it, do not import it all unasked
        cards = [f for f in files if self.is_mount(f) and (f.get_uri_scheme() in PHONE_SCHEMES or f.get_child("DCIM").query_exists(None))]
        if cards: self.wanted = cards[0]; self.show_wanted()
        rest = [f for f in files if f not in cards]
        if rest: self.win.import_uris(rest)
        return 0

    def is_mount(self, f): return any(m.get_root().equal(f) for m in Gio.VolumeMonitor.get().get_mounts())

    def show_wanted(self):
        for d in self.win.devices.list:
            if d.root and (d.root.equal(self.wanted) or self.wanted.has_prefix(d.root)):
                self.wanted = None
                self.win.show_source(("device", d.id))
                return


def main(): run(PhotosApp())


if __name__ == "__main__": main()
