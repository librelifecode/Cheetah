"""List view (with triangles that open folders in place) and column view."""
import time

from gi.repository import GObject

from ..config import conf
from ..ui import Gdk, GLib, Gtk, Pango, dark, label, scrolled, vbox
from . import images
from .canvas import ACTIONS, DRAG, TARGETS, ask, drag_picture, drop_action
from .model import Folder, file_for, ordered, parent_of, scheme
from .ops import split_ext


class Rows(Gtk.TreeView):
    """A list of items that selects, drags, drops and renames like the icon view.
    Column 0 of the store holds the Item (or None for a "Loading" row)."""

    def __init__(self, host, icon=16):
        self.store = Gtk.TreeStore(GObject.TYPE_PYOBJECT)
        super().__init__(model=self.store, headers_visible=False, enable_search=False, activate_on_single_click=False)
        self.host, self.icon = host, icon
        self.iters, self.pressed, self.over, self.slow, self.quiet = {}, None, None, 0, False
        self.edited = None
        self.typed, self.typed_at = "", 0
        self.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE)
        self.get_selection().connect("changed", lambda *a: self.quiet or self.host.selection_changed())
        self.set_rubber_banding(True)
        self.name_col = Gtk.TreeViewColumn("Name")
        self.pix, self.name = Gtk.CellRendererPixbuf(xpad=3), Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.name_col.pack_start(self.pix, False); self.name_col.pack_start(self.name, True)
        self.name_col.set_cell_data_func(self.pix, self._pix); self.name_col.set_cell_data_func(self.name, self._name)
        self.append_column(self.name_col)
        self.name.connect("edited", self._edited); self.name.connect("editing-canceled", lambda *a: self._edit_over())
        self.name.connect("editing-started", self._editing)
        for s, f in (("button-press-event", self.press), ("button-release-event", self.release), ("motion-notify-event", self.motion), ("key-press-event", self.key), ("row-activated", self._activated),
                     ("drag-begin", self.begin), ("drag-data-get", self.get), ("drag-end", self.end), ("drag-motion", self.over_), ("drag-leave", self.leave), ("drag-drop", self.drop),
                     ("drag-data-received", self.received)):
            self.connect(s, f)
        self.drag_dest_set(0, TARGETS, ACTIONS)

    # --- cells
    def _pix(self, col, cell, model, it, *a):
        i = model[it][0]
        cell.props.surface = images.item_surface(i, self.icon, self.get_scale_factor(), self.queue_draw, thumbs=False) if i else None

    def _name(self, col, cell, model, it, *a):
        i = model[it][0]
        cell.props.text = i.name if i else "Loading…"
        dim = i is None or i.hidden or i.uri in self.host.cut_uris()
        cell.props.foreground = "#808086" if dim else None

    def item(self, path): return self.store[path][0]

    def put(self, items, parent=None):
        """Show items under parent. Rows that stay the same are left alone."""
        old = []
        c = self.store.iter_children(parent)
        while c: old.append(self.store[c][0]); c = self.store.iter_next(c)
        if [i and i.uri for i in old] == [i.uri for i in items]:
            c = self.store.iter_children(parent)
            for i in items: self.store[c][0] = i; c = self.store.iter_next(c)
            return False
        sel = {i.uri for i in self.selected()}
        self.quiet = True
        want = {i.uri for i in items}
        c = self.store.iter_children(parent)
        while c:                                                    # remove what is gone
            i = self.store[c][0]; n = self.store.iter_next(c)
            if i is None or i.uri not in want: self._forget(c); self.store.remove(c)
            c = n
        have = {}
        c = self.store.iter_children(parent)
        while c: have[self.store[c][0].uri] = c; c = self.store.iter_next(c)
        prev = None
        for i in items:                                             # insert and reorder
            c = have.get(i.uri)
            if c is None:
                c = self.store.insert_after(parent, prev, [i])
                if self.expandable(i): self.store.append(c, [None])
            else:
                self.store[c][0] = i
                nxt = self.store.iter_next(prev) if prev else self.store.iter_children(parent)
                if nxt is None or self.store.get_path(nxt) != self.store.get_path(c): self.store.move_after(c, prev)
            self.iters[i.uri] = c
            prev = c
        self.quiet = False
        if {i.uri for i in self.selected()} != sel: self.host.selection_changed()
        return True

    def _forget(self, it):
        i = self.store[it][0]
        if i: self.iters.pop(i.uri, None); self.closed(i.uri)
        c = self.store.iter_children(it)
        while c: self._forget(c); c = self.store.iter_next(c)

    def expandable(self, i): return False
    def closed(self, uri): pass
    def default_uri(self): return self.host.place()

    # --- selection
    def selected(self):
        m, paths = self.get_selection().get_selected_rows()
        return [i for i in (m[p][0] for p in paths) if i]

    def select(self, uris, scroll=True, tell=True):
        s = self.get_selection()
        self.quiet = True
        s.unselect_all()
        first = None
        for u in uris:
            it = self.iters.get(u)
            if it is None: continue
            p = self.store.get_path(it)
            self.expand_to_path(p) if p.get_depth() > 1 else None
            if first is None: first = p; self.set_cursor(p, None, False)
            s.select_path(p)
        if first and scroll: self.scroll_to_cell(first, None, False, 0, 0)
        self.quiet = False
        if tell: self.host.selection_changed()

    def _hit(self, x, y):
        """(path, item, on the triangle)"""
        r = self.get_path_at_pos(int(x), int(y))
        if not r: return None, None, False
        p, col = r[0], r[1]
        area = self.get_cell_area(p, col)
        return p, self.item(p), col is self.name_col and x < area.x

    # --- mouse
    def press(self, w, e):
        if e.window != self.get_bin_window(): return False
        self.grab_focus()
        if self.slow: GLib.source_remove(self.slow); self.slow = 0
        if e.button in (8, 9): self.host.navigate(e.button == 8); return True
        p, i, tri = self._hit(e.x, e.y)
        s = self.get_selection()
        if e.button == 3:
            if i and not s.path_is_selected(p): self.quiet = True; s.unselect_all(); self.quiet = False; self.set_cursor(p, None, False)
            elif not i: s.unselect_all()
            self.host.popup(self.selected(), e)
            return True
        if not p: s.unselect_all() if not e.state & Gdk.ModifierType.CONTROL_MASK else None; return False
        if tri or i is None: return False
        if e.type == Gdk.EventType._2BUTTON_PRESS and e.button == 1:
            self.pressed = None
            self.host.open_items(self.selected() or [i]); return True
        if e.type != Gdk.EventType.BUTTON_PRESS: return True
        if e.button == 2: self.select([i.uri], False); self.host.open_items([i], new=True); return True
        if e.button != 1: return False
        ctrl, shift = e.state & Gdk.ModifierType.CONTROL_MASK, e.state & Gdk.ModifierType.SHIFT_MASK
        on = s.path_is_selected(p)
        was = on and s.count_selected_rows() == 1
        self.pressed = dict(path=p, item=i, x=e.x, y=e.y, ev=e.copy(), wait=False, was=was)
        if ctrl:
            (s.unselect_path if on else s.select_path)(p)
        elif shift:
            cur = self.get_cursor()[0]
            if cur: s.unselect_all(); s.select_range(cur, p)
            else: s.select_path(p)
        elif on: self.pressed["wait"] = True
        else: self.set_cursor(p, None, False)
        return True

    def motion(self, w, e):
        p = self.pressed
        if not p or not e.state & Gdk.ModifierType.BUTTON1_MASK: return False
        if self.drag_check_threshold(int(p["x"]), int(p["y"]), int(e.x), int(e.y)):
            self.pressed = None
            self.get_selection().select_path(p["path"])
            self.grab = (p["x"], p["y"])
            x, y = self.convert_bin_window_to_widget_coords(int(p["x"]), int(p["y"]))
            self.drag_begin_with_coordinates(Gtk.TargetList.new(TARGETS), ACTIONS, 1, p["ev"], x, y)
        return True

    def release(self, w, e):
        p, self.pressed = self.pressed, None
        if not p or e.button != 1: return False
        if p["wait"]:
            if not p["was"]: self.set_cursor(p["path"], None, False)
            elif p["item"].renamable and not conf.get("desktop", "single_click"):
                area = self.get_cell_area(p["path"], self.name_col)
                if area.x + self.icon + 6 < e.x < area.x + area.width: self.slow = GLib.timeout_add(max(450, conf.get("mouse", "double_click") + 60), self._slow, p["item"])
        if conf.get("desktop", "single_click") and not e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.SHIFT_MASK): self.host.open_items([p["item"]])
        return True

    def _slow(self, i): self.slow = 0; self.start_edit(i); return False
    def _activated(self, *a): self.host.open_items(self.selected())

    # --- keyboard
    def key(self, w, e):
        k, mod = Gdk.keyval_name(e.keyval) or "", e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK)
        sel = self.selected()
        if k == "F2" and len(sel) == 1: self.start_edit(sel[0]); return True
        if k == "Menu": self.host.popup(sel, None); return True
        if k == "Escape": self.get_selection().unselect_all(); return True
        if k in ("Left", "Right") and not mod: return self.sideways(k == "Right")
        ch = Gdk.keyval_to_unicode(e.keyval)
        if not mod and ch > 32 and ch != 127 or not mod and ch == 32 and self.typed and time.monotonic() - self.typed_at < 1:
            now = time.monotonic()
            self.typed = (self.typed if now - self.typed_at < 1 else "") + chr(ch).casefold(); self.typed_at = now
            for r in self.store:
                if r[0] and r[0].name.casefold().startswith(self.typed): self.set_cursor(r.path, None, False); break
            return True
        return False

    def sideways(self, right):
        p = self.get_cursor()[0]
        if not p: return False
        if right: self.expand_row(p, False)
        elif self.row_expanded(p): self.collapse_row(p)
        elif p.get_depth() > 1: p.up(); self.set_cursor(p, None, False)
        return True

    # --- renaming
    def start_edit(self, i):
        if not i.renamable or i.uri not in self.iters: self.error_bell(); return
        self.edited = i
        self.name.props.editable = True
        self.set_cursor_on_cell(self.store.get_path(self.iters[i.uri]), self.name_col, self.name, True)

    def _editing(self, cell, entry, path):
        i = self.edited
        if not i: return
        raw = i.info.get_edit_name() if i.info else i.name
        entry.set_text(raw)
        GLib.idle_add(lambda: entry.select_region(0, len(split_ext(raw, i.is_dir)[0])) and False)

    def _edit_over(self): self.edited = None; self.name.props.editable = False; self.host.edit_over()

    def _edited(self, cell, path, text):
        i = self.edited
        self._edit_over()
        if i and text.strip() and text.strip() != i.name: self.host.rename_item(i, text.strip())

    # --- drag and drop
    def begin(self, w, ctx):
        items = self.selected()
        gx, gy = self.grab
        spots = []
        for i in items[:40]:
            a = self.get_cell_area(self.store.get_path(self.iters[i.uri]), self.name_col)
            lay = self.create_pango_layout(i.name[:60])
            spots.append((images.item_surface(i, self.icon, self.get_scale_factor(), self.queue_draw, thumbs=False), lay, a.x + 3 - gx, a.y + (a.height - self.icon) / 2 - gy, a.x + self.icon + 9 - gx, a.y + 2 - gy))
        DRAG.clear()
        DRAG.update(view=self, items=items, uris=[i.uri for i in items], fs=[i.fs for i in items], virtual=all(not i.real for i in items))
        if spots: Gtk.drag_set_icon_surface(ctx, drag_picture(self, spots, self.get_scale_factor()))

    def get(self, w, ctx, data, info, t): data.set_uris([i.uri for i in DRAG.get("items", ()) if not i.uri.startswith("volume:")])
    def end(self, w, ctx): DRAG.clear()

    def _target(self, x, y):
        bx, by = self.convert_widget_to_bin_window_coords(x, y)
        r = self.get_path_at_pos(bx, by) if by >= 0 else None
        i = self.item(r[0]) if r else None
        if i and (i.is_dir or i.app) and i.uri not in DRAG.get("uris", ()): return r[0], i
        return None, None

    def over_(self, w, ctx, x, y, t):
        p, i = self._target(x, y)
        if i: a = Gdk.DragAction.COPY if i.app else drop_action(ctx, i.fs, t)
        elif DRAG.get("view") is self or not self.host.accepts_drops(): a = 0
        else: a = drop_action(ctx, self.host.fs(), t)
        self.set_drag_dest_row(p, Gtk.TreeViewDropPosition.INTO_OR_AFTER) if p else self.set_drag_dest_row(None, 0)
        Gdk.drag_status(ctx, a, t)
        return True

    def leave(self, *a): self.set_drag_dest_row(None, 0)

    def drop(self, w, ctx, x, y, t):
        target = self.drag_dest_find_target(ctx, None)
        if not target or target.name() == "NONE": return False
        self.drag_get_data(ctx, target, t)
        return True

    def received(self, w, ctx, x, y, data, info, t):
        self.stop_emission_by_name("drag-data-received")
        uris = data.get_uris() or []
        _, i = self._target(x, y)
        a = ctx.get_selected_action() or drop_action(ctx, i.fs if i else self.host.fs(), t)
        Gtk.drag_finish(ctx, bool(uris), False, t)
        if not uris: return
        if i and i.app: self.host.open_with(i.app, uris)
        else: self.host.drop(uris, i, a, None, self.default_uri())


class ListView(Gtk.Box):
    """Rows with sortable columns; triangles open folders in place."""

    def __init__(self, host):
        super().__init__()
        self.host = host
        self.folders = {}
        self.rows = rows = Rows(self)
        rows.set_headers_visible(True)
        rows.get_style_context().add_class("finder-list")
        rows.expandable = lambda i: i.is_dir and i.real and not i.link
        rows.closed = self._closed
        rows.set_enable_tree_lines(False)
        rows.name_col.set_resizable(True); rows.name_col.set_expand(True); rows.name_col.set_min_width(160)
        rows.name_col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); rows.name_col.set_fixed_width(230)
        self.cols = {"name": rows.name_col}
        for key, title, width, right, text in (("date", "Date Modified", 178, 0, lambda i: i.date_text()), ("size", "Size", 74, 1, lambda i: i.size_text()), ("kind", "Kind", 130, 0, lambda i: i.kind())):
            r = Gtk.CellRendererText(xalign=right, ellipsize=Pango.EllipsizeMode.END, xpad=6)
            c = Gtk.TreeViewColumn(title, r)
            c.set_cell_data_func(r, self._cell, text)
            c.set_sizing(Gtk.TreeViewColumnSizing.FIXED); c.set_fixed_width(width); c.set_resizable(True); c.set_alignment(right)
            rows.append_column(c); self.cols[key] = c
        for key, c in self.cols.items(): c.set_clickable(True); c.connect("clicked", lambda c, k=key: self.host.sort_by(k))
        rows.connect("test-expand-row", self._expand); rows.connect("row-collapsed", lambda t, it, p: self._collapsed(it))
        rows.connect("row-expanded", lambda t, it, p: self._opened(it))
        self.pack_start(scrolled(rows, corner=True), True, True, 0)

    def __getattr__(self, n): return ask(self, "host", n)

    def _cell(self, col, cell, model, it, text):
        i = model[it][0]
        cell.props.text = text(i) if i else ""
        cell.props.foreground = "#808086" if i is None or i.hidden else None

    def set_items(self, items):
        if self.rows.edited: return
        by, rev = self.host.sorting()
        for k, c in self.cols.items():
            c.set_sort_indicator(k == by); c.set_sort_order(Gtk.SortType.DESCENDING if rev else Gtk.SortType.ASCENDING)
            for cell in c.get_cells(): cell.props.cell_background = ("#25282e" if dark() else "#e9eff7") if k == by else None      # the sorted column is tinted
        self.rows.put(items)
        for f in self.folders.values(): self._fill(f)
        self.rows.queue_draw()

    def edit_over(self): self.host.edit_over()

    def _expand(self, tree, it, path):
        i = self.rows.store[it][0]
        if i and i.uri not in self.folders: self.folders[i.uri] = Folder(i.uri, self._fill)
        return False

    def _opened(self, it):
        i = self.rows.store[it][0]
        f = self.folders.get(i.uri) if i else None
        if f and not f.loading: self._fill(f)

    def _fill(self, folder):
        it = self.rows.iters.get(folder.uri)
        if it is None or self.rows.edited: return
        path = self.rows.store.get_path(it)
        was = self.rows.row_expanded(path)
        items = ordered(folder.shown(), *self.host.sorting())
        self.rows.put(items, it)
        if was and items and not self.rows.row_expanded(path): self.rows.expand_row(path, False)

    def _closed(self, uri):
        f = self.folders.pop(uri, None)
        if f: f.close()

    def _collapsed(self, it):
        i = self.rows.store[it][0]
        if not i or i.uri not in self.folders: return
        self._closed(i.uri)
        c = self.rows.store.iter_children(it)
        while c:
            self.rows._forget(c)
            if not self.rows.store.remove(c): break
        self.rows.store.append(it, [None])

    def close(self):
        for u in list(self.folders): self._closed(u)

    def selected(self): return self.rows.selected()
    def select(self, uris): self.rows.select(uris)
    def select_all(self): self.rows.get_selection().select_all()
    def focus_view(self): self.rows.grab_focus()
    def start_edit(self, i): self.rows.start_edit(i)


class Column(Gtk.Box):
    WIDTH = 190

    def __init__(self, view, uri):
        super().__init__()
        self.view, self.uri, self.want = view, uri, None
        self.rows = Rows(self)
        r = Gtk.CellRendererText(xalign=1, xpad=6)
        self.rows.name_col.pack_end(r, False)
        self.rows.name_col.set_cell_data_func(r, lambda c, cell, m, it, *a: cell.set_property("text", "▸" if m[it][0] and m[it][0].is_dir else ""))
        self.rows.default_uri = lambda: uri
        self.rows.sideways = self._sideways
        sw = scrolled(self.rows, Gtk.PolicyType.NEVER, Gtk.PolicyType.ALWAYS)
        sw.set_size_request(self.WIDTH, -1)
        self.pack_start(sw, True, True, 0)
        self.grip = Gtk.EventBox(); self.grip.set_size_request(5, -1); self.grip.get_style_context().add_class("column-grip")
        self.grip.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_MOTION_MASK)
        self.grip.connect("realize", lambda w: w.get_window().set_cursor(Gdk.Cursor.new_from_name(w.get_display(), "col-resize")))
        self.grip.connect("button-press-event", lambda w, e: setattr(self, "from_", (e.x_root, sw.get_allocated_width())))
        self.grip.connect("motion-notify-event", lambda w, e: sw.set_size_request(int(max(90, self.from_[1] + e.x_root - self.from_[0])), -1))
        self.pack_start(self.grip, False, False, 0)
        self.folder = Folder(uri, self.filled, view.host.folder_failed)

    def __getattr__(self, n): return ask(self, "view", n)

    def filled(self, folder):
        if self.rows.edited: return
        self.rows.put(ordered(folder.shown(), *self.view.host.sorting()))
        if self.want and self.want in self.rows.iters:
            u, self.want = self.want, None
            self.rows.select([u], tell=False)
        self.view.host.folder_changed(folder)

    def fs(self):
        i = next(iter(self.folder.items.values()), None)
        return i.fs if i else None
    def accepts_drops(self): return scheme(self.uri) not in ("computer", "applications")
    def selection_changed(self):
        if not self.want: self.view.picked(self)
    def edit_over(self): self.filled(self.folder)

    def _sideways(self, right):
        n = self.view.columns.index(self) + (1 if right else -1)
        if 0 <= n < len(self.view.columns):
            c = self.view.columns[n]
            c.rows.grab_focus()
            if right and not c.rows.selected() and len(c.rows.store): c.rows.set_cursor(Gtk.TreePath.new_first(), None, False)
            elif not right: self.view.picked(c)
        return True


class ColumnView(Gtk.Box):
    def __init__(self, host):
        super().__init__()
        self.host, self.columns, self.preview = host, [], None
        self.row = Gtk.Box()
        self.sw = scrolled(self.row, Gtk.PolicyType.ALWAYS, Gtk.PolicyType.NEVER)
        self.sw.get_style_context().add_class("columns")
        self.pack_start(self.sw, True, True, 0)

    def __getattr__(self, n): return ask(self, "host", n)

    def show_place(self, uri):
        """Show uri with its enclosing folders to the left."""
        have = [c.uri for c in self.columns]
        if uri in have: self._cut(have.index(uri) + 1); self.columns[-1].rows.get_selection().unselect_all(); return
        for c in list(self.columns): self._drop(c)
        chain, u = [uri], uri
        while scheme(uri) == "file" and u != "file:///":
            u = parent_of(u)
            if not u or scheme(u) != "file": break
            chain.insert(0, u)
        for a, b in zip(chain, chain[1:] + [None]): self._add(a).want = b
        self._end()

    def _add(self, uri):
        c = Column(self, uri)
        self.columns.append(c); self.row.pack_start(c, False, False, 0); c.show_all()
        return c

    def _drop(self, c): self.columns.remove(c); c.folder.close(); self.row.remove(c); c.destroy()

    def _cut(self, n):
        for c in self.columns[n:][::-1]: self._drop(c)
        if self.preview: self.row.remove(self.preview); self.preview = None

    def _end(self):
        def go():
            a = self.sw.get_hadjustment() if self.host.view is self else None
            if a: a.set_value(a.get_upper() - a.get_page_size())
            return False
        GLib.timeout_add(60, go)

    def picked(self, col):
        if col not in self.columns: return
        n = self.columns.index(col) + 1
        sel = col.rows.selected()
        folder = sel[0] if len(sel) == 1 and sel[0].is_dir and not (sel[0].volume and not sel[0].mount) else None
        if folder and n < len(self.columns) and self.columns[n].uri == folder.target:
            self._cut(n + 1); self.columns[n].rows.quiet = True; self.columns[n].rows.get_selection().unselect_all(); self.columns[n].rows.quiet = False
        else:
            self._cut(n)
            if folder: self._add(folder.target)
            elif len(sel) == 1: self._preview(sel[0])
        self._end()
        self.host.place_changed(); self.host.selection_changed()

    def _preview(self, i):
        v = vbox(spacing=4, margin=14)
        v.set_size_request(230, -1)
        pic = Gtk.Image(); pic.set_size_request(-1, 150)

        def paint():
            pb = images.thumbnail(i, 256, paint)
            if pb:
                k = min(200 / pb.get_width(), 150 / pb.get_height(), 1)
                from ..ui import GdkPixbuf
                pic.set_from_pixbuf(pb.scale_simple(max(1, int(pb.get_width() * k)), max(1, int(pb.get_height() * k)), GdkPixbuf.InterpType.BILINEAR))
            else: pic.set_from_surface(images.icon_surface(i.icon, 128, self.get_scale_factor()))
        paint()
        v.pack_start(pic, False, False, 6)
        v.pack_start(label(i.name, "aqua-strong", x=.5, wrap=True, max_width_chars=26, justify=Gtk.Justification.CENTER), False, False, 4)
        g = Gtk.Grid(column_spacing=6, row_spacing=3, halign=Gtk.Align.CENTER)
        for n, (a, b) in enumerate((("Kind:", i.kind()), ("Size:", i.size_text()), ("Modified:", i.date_text()))):
            g.attach(label(a, "aqua-small", x=1), 0, n, 1, 1); g.attach(label(b, "aqua-small", ellipsize=Pango.EllipsizeMode.END, max_width_chars=26), 1, n, 1, 1)
        v.pack_start(g, False, False, 0)
        from . import ops
        if i.path and i.ctype in ops.ARCHIVES:
            from .peek import archive_peek
            v.pack_start(Gtk.Separator(), False, False, 6); v.pack_start(archive_peek(i.path, 200), False, False, 0)
        self.preview = v
        self.row.pack_start(v, False, False, 0); v.show_all()

    def active(self):
        f = self.get_toplevel().get_focus() if self.get_toplevel() else None
        return next((c for c in self.columns if c.rows is f), None)

    def place(self): return self.columns[-1].uri if self.columns else "file:///"
    def set_items(self, items):
        for c in self.columns: c.filled(c.folder)

    def selected(self):
        """The deepest selection; an open folder counts once the pointer or keyboard is in its parent."""
        a = self.active()
        if a and a.rows.selected(): return a.rows.selected()
        for c in reversed(self.columns):
            if c.rows.selected(): return c.rows.selected()
        return []

    def select(self, uris):
        if not uris or not self.columns: return
        p = parent_of(uris[0])
        for c in self.columns:
            if c.uri == p:
                if uris[0] in c.rows.iters: c.rows.select(uris)
                else: c.want = uris[0]
                return

    def select_all(self): (self.active() or self.columns[-1]).rows.get_selection().select_all()
    def focus_view(self): self.columns and self.columns[-1].rows.grab_focus()
    def start_edit(self, i):
        for c in self.columns:
            if i.uri in c.rows.iters: c.rows.start_edit(i); return

    def close(self):
        for c in list(self.columns): c.folder.close()
