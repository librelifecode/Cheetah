"""A Finder window: toolbar, status line and one of the three views."""
from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, Pango, Window, alert, build_menu, button, hbox, human_size, label, vbox, x11
from . import ops
from .actions import Finding
from .canvas import IconView
from .lists import ColumnView, ListView
from .model import Folder, file_for, icon_of, ordered, parent_of, scheme, title_of

VIEWS = ("icon", "list", "column")


class ViewButton(Gtk.DrawingArea):
    """The three-part View control."""

    def __init__(self, win):
        super().__init__(valign=Gtk.Align.CENTER)
        self.win, self.down = win, None
        self.set_size_request(78, 24)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        self.connect("draw", self.draw)
        self.connect("button-press-event", lambda w, e: (setattr(self, "down", min(2, max(0, int(e.x // 26)))), self.queue_draw()) and True)
        self.connect("button-release-event", self.up)
        self.set_tooltip_text("Show as icons, a list or columns")

    def up(self, w, e):
        k, self.down = self.down, None
        self.queue_draw()
        if k is not None and k == int(e.x // 26): self.win.set_view(VIEWS[k])
        return True

    def draw(self, w, cr):
        import cairo
        from ..ui import accent_gel, dark, rounded
        from . import images  # noqa: F401
        night = dark()
        rounded(cr, .5, .5, 77, 22, 4)
        path = cr.copy_path()
        cr.save(); cr.clip()
        for k, name in enumerate(VIEWS):
            on, down = self.win.kind == name, self.down == k
            g = cairo.LinearGradient(0, 0, 0, 23)
            if on or down:
                a, b, c = accent_gel()
            elif night: a, b, c = (.44, .44, .46), (.29, .29, .31), (.38, .38, .40)
            else: a, b, c = (1, 1, 1), (.90, .90, .91), (.98, .98, .98)
            for o, col in ((0, a), (.5, b), (1, c)): g.add_color_stop_rgb(o, *col)
            cr.rectangle(k * 26, 0, 26, 24); cr.set_source(g); cr.fill()
            cr.set_source_rgba(*((.05, .1, .25, 1) if on else (.88, .88, .9, 1) if night else (.25, .25, .28, 1)))
            x, y = k * 26 + 7, 6
            if k == 0:
                for i in range(2):
                    for j in range(2): cr.rectangle(x + i * 7, y + j * 6.5, 4.6, 4.6)
                cr.fill()
            elif k == 1:
                for j in range(4): cr.rectangle(x, y + j * 3.2, 12, 1.4)
                cr.fill()
            else:
                cr.set_line_width(1.2); cr.rectangle(x + .1, y - .1, 12, 11)
                for i in (4, 8): cr.move_to(x + i + .1, y); cr.line_to(x + i + .1, y + 11)
                cr.stroke()
        cr.restore()
        cr.set_line_width(1); cr.set_source_rgba(.35, .35, .4, .9)
        for k in (1, 2): cr.move_to(k * 26 + .5, 1); cr.line_to(k * 26 + .5, 23); cr.stroke()
        cr.append_path(path); cr.stroke()


class FinderWindow(Finding, Window):
    def __init__(self, app, uri, view=None, kept=None):
        """kept: how it was when the desktop was reloaded, from keep()."""
        g = kept["size"] if kept else conf.get("finder", "window_size", "640x400").split("x")
        Window.__init__(self, app, "", int(g[0]), int(g[1]))
        self.param_actions()
        self.kind = view if view in VIEWS else conf.get("finder", "view")
        if self.kind not in VIEWS: self.kind = "icon"
        self.uri, self.folder, self.back, self.forward, self.later, self.view = uri, None, [], [], (), None
        self.by, self.rev = conf.get("finder", "sort"), conf.get("finder", "sort_reversed")
        if kept: self.by, self.rev, self.back, self.forward = kept["sort"], kept["reversed"], list(kept["back"]), list(kept["forward"])
        self.size = conf.get("finder", "icon_size")
        for name, value in (("view", self.kind), ("sort", self.by)):
            a = Gio.SimpleAction.new_stateful(name, GLib.VariantType("s"), GLib.Variant("s", value))
            a.connect("activate", lambda a, v, n=name: self.set_view(v.get_string()) if n == "view" else self.sort_by(v.get_string(), False))
            self.add_action(a)
        a = Gio.SimpleAction.new_stateful("hidden", None, GLib.Variant("b", conf.get("finder", "show_hidden")))
        a.connect("activate", lambda *x: conf.set("finder", "show_hidden", not conf.get("finder", "show_hidden")))
        self.add_action(a)

        t = self.add_toolbar(conf.get("finder", "toolbar"))
        self.back_btn = t.tool("go-previous", "Back", self.act_back)
        self.vb = ViewButton(self)
        t.add_widget(self.vb, "View")
        t.space(False, line=True)
        for icon, text, where in (("computer", "Computer", "computer:///"), ("user-home", "Home", GLib.filename_to_uri(GLib.get_home_dir())), ("folder-favorites", "Favorites", "favorites:///"), ("folder-applications", "Applications", "applications:///")):
            b = t.tool(icon, text, lambda w=where: self.go(w))
            self._drops(b, where)
        self.status = label("", "aqua-small", x=.5, ellipsize=Pango.EllipsizeMode.END)
        self.bar = hbox((self.status,), spacing=6); self.bar.get_style_context().add_class("finder-status")
        self.empty_btn = button("Empty", lambda: app.empty_trash(self)); self.empty_btn.set_no_show_all(True); self.empty_btn.get_style_context().add_class("small")
        self.bar.pack_end(self.empty_btn, False, False, 0)
        self.box.pack_start(self.bar, False, False, 0)
        self.holder = Gtk.Box(); self.holder.get_style_context().add_class("finder-view")
        self.box.pack_start(self.holder, True, True, 0)
        self.busy = 0
        self.connect("destroy", self._gone)
        self.connect("key-press-event", self._keys)
        self.connect("configure-event", self._sized)
        self.connect("notify::is-active", lambda *a: self.is_active() and self.update_actions())
        self.watch = conf.watch(self.conf_changed)
        self.make_view()
        self.go(uri, remember=False)
        if kept: self.put_back(kept)
        self.show_all()
        self.view.focus_view()

    # --- over a reload of the desktop
    def keep(self):
        x = self.xid()
        return dict(place=self.place(), view=self.kind, sort=self.by, reversed=self.rev, back=self.back[-20:], forward=self.forward[-20:], selected=self.uris()[:200],
                    size=[int(n) for n in self.last_size.split("x")] if self.last_size else self.get_size(), at=self.get_position(), maximized=self.is_maximized(),
                    minimized=x11.atom("_NET_WM_STATE_HIDDEN") in (x11.get(x, "_NET_WM_STATE") or ()), desktop=(x11.get(x, "_NET_WM_DESKTOP") or [None])[0], front=(x11.get(x11.root, "_NET_ACTIVE_WINDOW") or [0])[0] == x)

    def put_back(self, d):
        """Before it is shown: where it was, and without coming to the front unless it was there."""
        self.set_focus_on_map(d["front"]); self.move(*d["at"])
        if d["maximized"]: self.maximize()
        if d["minimized"]: self.iconify()
        self.realize()
        if d["desktop"] is not None: x11.set_longs(self.xid(), "_NET_WM_DESKTOP", [d["desktop"]])
        self.select_later(d["selected"])

    # --- place
    def place(self): return self.view.place() if self.kind == "column" and self.view else self.uri
    def sorting(self): return self.by, self.rev
    def icon_size(self): return self.size

    def go(self, uri, new=False, remember=True):
        if uri.startswith("volume:"): return
        if new: self.app.open_folder(uri); return
        if remember and uri != self.place(): self.back.append(self.place()); self.forward.clear()
        self.uri = uri
        self.show_place()

    def show_place(self):
        if self.folder: self.folder.close(); self.folder = None
        if self.kind == "column": self.view.show_place(self.uri)
        else:
            self.view.set_items([])
            self.folder = Folder(self.uri, self.folder_changed, self.folder_failed)
        self.place_changed()

    def place_changed(self):
        u = self.place()
        self.set_title(title_of(u))
        try: self.set_icon(None); self.set_icon_name("cheetah-finder")
        except GLib.Error: pass
        self.back_btn.set_sensitive(bool(self.back))
        self.enable("back", bool(self.back)); self.enable("forward", bool(self.forward)); self.enable("up", bool(parent_of(u)))
        self.empty_btn.set_visible(u == "trash:///")
        p = file_for(u).get_path() if scheme(u) == "file" else None
        if self.get_realized(): self._path_hint(p)
        else: self.connect("realize", lambda *a: self._path_hint(file_for(self.place()).get_path()))
        self.app.remember_place(u)
        self.update_status(); self.update_actions()

    def _path_hint(self, p):
        if p and self.xid(): x11.set_longs(self.xid(), "_CHEETAH_FOLDER", [1])

    def navigate(self, back):
        src, dst = (self.back, self.forward) if back else (self.forward, self.back)
        if not src: return
        was = self.place()
        dst.append(was)
        self.uri = src.pop()
        self.show_place()
        self.later = (was,)                                         # come back to where we were

    def folder_changed(self, folder):
        if folder is self.folder and self.view:
            self.view.set_items(ordered(folder.shown(), self.by, self.rev))
        self._select_later()
        self.update_status(); self.update_actions()

    def folder_failed(self, folder, e):
        if folder is not self.folder and self.kind != "column": return
        if ops.is_err(e, ops.E.NOT_MOUNTED): self._mount_enclosing(folder); return
        if ops.is_err(e, ops.E.NOT_FOUND):                          # the folder went away: move up to one that exists
            f = folder.file
            while f and not ops.exists(f): f = f.get_parent()
            GLib.idle_add(lambda: self.view and self.go(f.get_uri() if f else GLib.filename_to_uri(GLib.get_home_dir()), remember=False) and False)
            return
        alert(self, "“%s” could not be opened." % title_of(folder.uri), ops.explain(e))

    def _mount_enclosing(self, folder):
        op = Gtk.MountOperation.new(self)

        def done(f, res):
            try: f.mount_enclosing_volume_finish(res)
            except GLib.Error as e:
                if not ops.is_err(e, ops.E.FAILED_HANDLED, ops.E.CANCELLED, ops.E.ALREADY_MOUNTED): alert(self, "The server could not be reached.", e.message)
                return
            if self.view: self.show_place()
        folder.file.mount_enclosing_volume(0, op, None, done)

    def select_later(self, uris, edit=False):
        self.later, self.edit_later = tuple(uris), edit
        self._select_later()

    edit_later = False

    def _select_later(self):
        if not self.later or not self.view: return
        have = self.view.canvas.index if self.kind == "icon" else self.view.rows.iters if self.kind == "list" else {u for c in self.view.columns for u in c.rows.iters}
        hit = [u for u in self.later if u in have]
        if not hit: return
        self.later = ()
        self.view.select(hit)
        if self.edit_later:
            self.edit_later = False
            i = next((i for i in self.view.selected() if i.uri == hit[0]), None)
            if i: GLib.idle_add(lambda: self.view.start_edit(i) and False)

    def edit_over(self):
        if self.folder: self.folder_changed(self.folder)

    # --- views
    def make_view(self):
        if self.view:
            self.view.close(); self.view.destroy()
        self.view = {"icon": IconView, "list": ListView, "column": ColumnView}[self.kind](self)
        self.holder.pack_start(self.view, True, True, 0)
        self.view.show_all()

    def set_view(self, kind):
        if kind == self.kind: return
        sel, here = self.uris(), self.place()
        self.kind, self.uri = kind, here
        self.make_view()
        self.show_place()
        self.later = tuple(sel)
        self.lookup_action("view").set_state(GLib.Variant("s", kind))
        self.vb.queue_draw()
        conf.set("finder", "view", kind)
        self.view.focus_view()

    def sort_by(self, by, flip=True):
        self.rev = not self.rev if flip and by == self.by else False
        self.by = by
        self.lookup_action("sort").set_state(GLib.Variant("s", by))
        conf.set("finder", "sort", by); conf.set("finder", "sort_reversed", self.rev)
        self.refresh()

    def refresh(self):
        if self.kind == "column": self.view.set_items(None)
        elif self.folder: self.folder_changed(self.folder)

    def redraw(self): self.view.queue_draw()

    def conf_changed(self):
        self.lookup_action("hidden").set_state(GLib.Variant("b", conf.get("finder", "show_hidden")))
        s = conf.get("finder", "icon_size")
        if s != self.size: self.size = s
        self.vb.queue_draw()                                       # its colours are not the theme's
        self.refresh()

    # --- status line
    def selection_changed(self):
        if not self.busy: self.busy = GLib.idle_add(self._selected)

    def _selected(self):
        self.busy = 0
        if self.view: self.update_status(); self.update_actions(); self.app.selection_changed(self)
        return False

    def update_status(self):
        f = self.folder if self.kind != "column" else self.view.columns[-1].folder if self.view and self.view.columns else None
        if not f: return
        if f.loading and not f.items: self.status.set_text("Loading…"); return
        shown, sel = f.shown(), self.view.columns[-1].rows.selected() if self.kind == "column" else self.view.selected()
        n = len(shown)
        t = "%d of %d selected" % (len(sel), max(n, len(sel))) if sel else ops.plural(n, "item") if n else "No items"
        size = sum(i.size for i in sel if i.size > 0)
        if size: t += " (%s)" % human_size(size)
        if f.free is not None: t += ", %s available" % human_size(f.free)
        self.status.set_text(t)
        self.empty_btn.set_sensitive(n > 0)

    # --- actions
    def act_back(self): self.navigate(True)
    def act_forward(self): self.navigate(False)

    def act_up(self):
        here = self.place()
        p = parent_of(here)
        if p: self.go(p); self.later = (here,)

    def act_select_all(self):
        f = self.get_focus()
        if isinstance(f, Gtk.Entry): f.select_region(0, -1)
        else: self.view.select_all()

    def act_view_options(self):
        from .info import view_options
        view_options(self)

    def act_reload(self): self.show_place() if self.kind == "column" else self.folder.reload()
    def act_clean_up(self): self.sort_by("name", False)

    def act_connect(self):
        from .info import connect_dialog
        connect_dialog(self)

    def act_go_to(self):
        from .info import go_to
        go_to(self)

    def act_close_all(self):
        for w in self.app.browsers(): w.destroy()

    def toggle_toolbar(self):
        Window.toggle_toolbar(self)
        conf.set("finder", "toolbar", self.toolbar.get_visible())

    def view_entries(self): return [("Arrange", [("by Name", "win.sort::name"), ("by Date Modified", "win.sort::date"), ("by Size", "win.sort::size"), ("by Kind", "win.sort::kind")]), ("Show Hidden Items", "win.hidden"), ("Show View Options", "win.view-options")]

    def _keys(self, w, e):
        k = Gdk.keyval_name(e.keyval)
        if isinstance(self.get_focus(), Gtk.Entry): return False
        if self.quick_key(e): return True
        mod = e.state & Gtk.accelerator_get_default_mod_mask()
        if k == "BackSpace" and not mod: self.act_back(); return True
        if k == "Delete": self.act_delete() if mod == Gdk.ModifierType.SHIFT_MASK else self.act_trash() if not mod else None; return not mod or mod == Gdk.ModifierType.SHIFT_MASK
        if k == "Escape" and self.cut_uris(): self.cut_uris().clear(); self.app.redraw()
        if k in ("slash", "asciitilde") and not mod & ~Gdk.ModifierType.SHIFT_MASK and not self.view_typing(): self.act_go_to(); return True
        return False

    def view_typing(self): return False

    def _drops(self, b, where):
        """Folders in the toolbar take files too."""
        from .canvas import ACTIONS, TARGETS, drop_action
        b.drag_dest_set(Gtk.DestDefaults.HIGHLIGHT, TARGETS, ACTIONS)

        def over(w, ctx, x, y, t):
            ok = scheme(where) in ("file", "favorites")
            Gdk.drag_status(ctx, (Gdk.DragAction.LINK if scheme(where) == "favorites" and ctx.get_actions() & Gdk.DragAction.LINK else drop_action(ctx, None, t)) if ok else 0, t)
            return True

        def drop(w, ctx, x, y, t):
            target = w.drag_dest_find_target(ctx, None)
            if target: w.drag_get_data(ctx, target, t)
            return True

        def got(w, ctx, x, y, data, info, t):
            uris = data.get_uris() or []
            a = ctx.get_selected_action()
            Gtk.drag_finish(ctx, bool(uris), False, t)
            if uris: self.drop(uris, None, a, None, where)
        b.connect("drag-motion", over); b.connect("drag-drop", drop); b.connect("drag-data-received", got)

    def _sized(self, w, e):
        if self.is_maximized() or not self.get_realized(): return False
        self.last_size = "%dx%d" % self.get_size()
        return False

    last_size = None

    def _gone(self, *a):
        conf.unwatch(self.conf_changed)
        if self.last_size and self.last_size != conf.get("finder", "window_size", ""): conf.set("finder", "window_size", self.last_size)
        if self.folder: self.folder.close()
        if self.view: self.view.close()
        self.view = None
        self.app.window_gone(self)
