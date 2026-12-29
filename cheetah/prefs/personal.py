"""General, Desktop, Dock, Menu Bar, Screen Saver and Login."""
import glob
import os
import threading

import cairo

from .. import data_path, iconthemes
from ..accents import ACCENTS
from ..ui import GdkPixbuf, accent_rgb, file_dialog, real_font, rounded
from .kit import DRY, Gdk, Gio, GLib, Gtk, Pane, Pango, alert, button, conf, hbox, label, scrolled, spawn, themed_icon, vbox


def themes(kind):
    """Icon or cursor themes that are installed: (folder, name)."""
    out = {}
    for d in [os.path.expanduser("~/.icons"), os.path.join(GLib.get_user_data_dir(), "icons")] + [os.path.join(x, "icons") for x in GLib.get_system_data_dirs()]:
        for p in glob.glob(os.path.join(d, "*")):
            k = os.path.basename(p)
            if k in out or k in ("hicolor", "default", "locolor"): continue
            if kind == "cursor": ok = os.path.isdir(os.path.join(p, "cursors"))
            else: ok = False
            f = GLib.KeyFile(); name = k
            try:
                f.load_from_file(os.path.join(p, "index.theme"), GLib.KeyFileFlags.NONE); name = f.get_string("Icon Theme", "Name")
                if kind == "icon": ok = bool(f.get_string("Icon Theme", "Directories")) and "Hidden" not in f.get_keys("Icon Theme")[0]
            except GLib.Error: pass
            if ok: out[k] = name
    return sorted(out.items(), key=lambda x: x[1].casefold())


class General(Pane):
    ident, title, icon = "general", "General", "pref-general"

    def build(self):
        self.form()
        self.row("Appearance:", self.pop("appearance", "accent", [(k, a.title) for k, a in ACCENTS.items()]), note="For buttons, menus and window controls")
        self.row("Look:", self.radios("appearance", "dark", [(False, "Light"), (True, "Dark")]), note="Dark windows, menus and lists; the gel buttons stay")
        self.row(None, self.check("appearance", "pinstripes", "Show fine lines on windows, menus and the Dock"))
        self.icons = self.pop("appearance", "icon_theme", themes("icon"))
        self.add_theme = button("Add…", self.ask_theme); self.drop_theme = button("Remove…", self.ask_remove)
        self.row("Icons:", self.icons, self.add_theme, self.drop_theme)
        self.fetching = None
        self.told = label("", "aqua-small"); self.told.set_no_show_all(True); self.grid.attach(self.told, 1, self.grid.n, 1, 1); self.grid.n += 1
        self.syncs.append(self.sync_theme); self.sync_theme()
        self.row("Pointer:", self.pop("appearance", "cursor_theme", [("default", "Standard")] + themes("cursor")), self.pop("appearance", "cursor_size", [(24, "Normal"), (32, "Large"), (48, "Larger"), (64, "Largest")]))
        self.line(); self.form()
        self.row("Text:", self.font("font")); self.row("Fixed-width text:", self.font("mono_font"))
        self.row("Text smoothing:", self.smooth(), note="Open programs may need to be started again to follow")
        self.row("Everything's size:", self.pop("appearance", "dpi", [(96, "Normal"), (108, "A little larger"), (120, "Large (125%)"), (144, "Larger (150%)"), (192, "Double (200%)")]))
        self.line(); self.form()
        self.row("Click in the scroll bar to:", self.radios("appearance", "click_jumps", [(False, "Jump to the next page"), (True, "Scroll to here")], vertical=True))
        self.row(None, self.check("appearance", "animations", "Animate windows, menus and sheets"))
        self.line(); self.form()
        self.row("Number of recent items:", self.pop("appearance", "recent_items", [(0, "None"), (5, "5"), (10, "10"), (15, "15"), (20, "20"), (30, "30")]), note="Programs and documents under Recent Items in the paw menu")

    # --- icon themes from GitHub
    def sync_theme(self): self.drop_theme.set_sensitive(not self.fetching and bool(iconthemes.store_of(conf.get("appearance", "icon_theme"))))

    def list_themes(self):
        self.busy = True
        self.icons.remove_all()
        for k, t in themes("icon"): self.icons.append(k, t)
        self.icons.set_active_id(conf.get("appearance", "icon_theme"))
        self.busy = False
        self.sync_theme()

    def ask_theme(self, address=""):
        if self.fetching: self.fetching.stop(); return               # the button says Stop now
        e = Gtk.Entry(text=address, activates_default=True, width_chars=40)
        alert(self.win, "Enter the GitHub address of an icon theme.",
              "Cheetah downloads the theme and switches to it. Only its pictures are used. Themes belong to the people who made them: check that you may use the one you add.",
              ("Cancel", "Add"), lambda b: self.fetch_theme(e.get_text()) if b == "Add" and e.get_text().strip() else None, icon="pref-general", extra=e)
        e.grab_focus()

    def fetch_theme(self, address):
        if self.fetching: return
        try: iconthemes.parse(address)
        except iconthemes.Trouble as e: self.theme_trouble(address, str(e)); return

        def done(ident, trouble):
            self.fetching = None
            if self.gone: return                                     # the pane was closed meanwhile
            self.add_theme.set_label("Add…"); self.told.hide()
            if ident: conf.set("appearance", "icon_theme", ident)
            self.list_themes()
            if trouble: self.theme_trouble(address, trouble)
        self.told.show(); self.fetching = iconthemes.Fetch(address, self.told.set_text, done)
        self.add_theme.set_label("Stop"); self.sync_theme()

    def theme_trouble(self, address, text):
        alert(self.win, "The icon theme was not added.", text, ("Cancel", "Try Again"), lambda b: self.ask_theme(address) if b == "Try Again" else None)

    def ask_remove(self):
        ident = conf.get("appearance", "icon_theme")

        def f(b):
            if b != "Remove": return
            conf.set("appearance", "icon_theme", "Cheetah"); iconthemes.remove(ident); self.list_themes()
        alert(self.win, "Remove “%s”?" % (self.icons.get_active_text() or ident), "Its pictures are deleted, with any other themes from the same address, and Cheetah's own icons are used again.", ("Cancel", "Remove"), f)

    gone = False

    def closed(self):
        self.gone = True
        if self.fetching: self.fetching.stop()

    def font(self, key):
        b = Gtk.FontButton(font=self.real(key)); b.set_filter_func(None)
        self.syncs.append(lambda: b.set_font(self.real(key)))
        b.connect("font-set", lambda b: self.put("appearance", key, b.get_font()))
        return b

    @staticmethod
    def real(key): return real_font(conf.get("appearance", key))

    def smooth(self):
        rows = {"none": (0, "hintnone", "none"), "light": (1, "hintslight", "none"), "crisp": (1, "hintfull", "none"), "lcd": (1, "hintslight", "rgb"), "lcd-bgr": (1, "hintslight", "bgr")}
        c = Gtk.ComboBoxText()
        for k, t in (("light", "Standard — best for most displays"), ("crisp", "Crisp"), ("lcd", "Flat panel"), ("lcd-bgr", "Flat panel, reversed"), ("none", "Off")): c.append(k, t)

        def f():
            now = tuple(conf.get("appearance", k) for k in ("antialias", "hint_style", "rgba")); c.set_active_id(next((k for k, v in rows.items() if v == now), "none" if not now[0] else "light"))
        f(); self.syncs.append(f)
        c.connect("changed", lambda c: not self.busy and conf.set_many("appearance", dict(zip(("antialias", "hint_style", "rgba"), rows[c.get_active_id()]))))
        return c


class DesktopPane(Pane):
    ident, title, icon = "desktop", "Desktop", "pref-desktop"

    def build(self):
        self.stop = False
        self.well = Gtk.DrawingArea(); self.well.set_size_request(176, 116); self.well.connect("draw", self.draw_well)
        from ..docapp import takes_files
        takes_files(self.well, lambda p: self.choose(p[0]))
        self.name = label("", "aqua-strong", ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.places = Gtk.ComboBoxText(); self.filling = False; self.places.connect("changed", self.other)
        col = Gtk.ColorButton(title="Color"); c = Gdk.RGBA(); c.parse(conf.get("desktop", "color")); col.set_rgba(c)
        col.connect("color-set", lambda b: (self.put("desktop", "color", "#%02x%02x%02x" % tuple(int(round(v * 255)) for v in (b.get_rgba().red, b.get_rgba().green, b.get_rgba().blue))), self.sync()))
        side = Gtk.Grid(column_spacing=10, row_spacing=9, valign=Gtk.Align.CENTER)
        side.attach(self.name, 0, 0, 2, 1)
        for n, (t, w) in enumerate((("Fit:", self.pop("desktop", "mode", [("fill", "Fill the screen"), ("fit", "Fit to the screen"), ("stretch", "Stretch"), ("center", "Center"), ("tile", "Tile"), ("span", "Across all displays")], fn=self.well.queue_draw)), ("Color:", col), ("Collection:", self.places)), 1):
            side.attach(label(t, x=1), 0, n, 1, 1); w.set_halign(Gtk.Align.START); side.attach(w, 1, n, 1, 1)
        self.pack_start(hbox(self.well, (side,), spacing=20), False, False, 0)
        self.store = Gtk.ListStore(GdkPixbuf.Pixbuf, str, str)
        self.view = Gtk.IconView(model=self.store, pixbuf_column=0, tooltip_column=2, item_width=104, columns=-1, activate_on_single_click=True, row_spacing=4, column_spacing=4)
        self.view.connect("selection-changed", lambda v: [self.choose(self.store[p][1]) for p in v.get_selected_items()])
        s = scrolled(self.view, Gtk.PolicyType.NEVER, Gtk.PolicyType.ALWAYS, frame=True); s.set_size_request(520, 190); self.pack_start(s, True, True, 0)
        self.form()
        self.row("Icons:", vbox(self.check("desktop", "icons", "Show icons on the desktop"), self.check("desktop", "grid", "Snap icons to a grid"), self.check("desktop", "show_disks", "Show disks"), self.check("desktop", "show_home", "Show my home folder"), self.check("desktop", "hide_desktop_files", "Hide .desktop files"), self.check("desktop", "single_click", "Open things with a single click"), spacing=4))
        self.row("Icon size:", self.slide("desktop", "icon_size", 32, 128, 16, "Small", "Large", marks=(32, 48, 64, 96, 128)))
        self.folder = label("", ellipsize=Pango.EllipsizeMode.MIDDLE, max_width_chars=28)
        self.row("Wallpaper folder:", self.folder, button("Choose…", self.ask_folder), self.restore("desktop", "folder", "Don't Use"))
        every = self.pop("desktop", "rotate", [(0, "Never"), (300, "Every 5 minutes"), (1800, "Every 30 minutes"), (3600, "Every hour"), (86400, "Every day")])
        rnd = self.check("desktop", "random", "In random order")
        g = lambda *a: rnd.set_sensitive(every.get_active_id() != "0"); g(); every.connect("changed", g)
        self.row("Change picture:", every, rnd, note="Goes through the wallpaper folder. Without one, through the folder of the picture shown now.")
        self.syncs.append(self.now); self.now()
        self.shown = None; self.syncs.append(self.show_folder); self.show_folder()

    def show_folder(self):
        """The wallpaper folder was set, or taken away: it leads the collections."""
        folder = conf.get("desktop", "folder")
        if folder == self.shown: return
        self.shown, p = folder, os.path.expanduser(folder)
        self.folder.set_text("None" if not p else (os.path.basename(p.rstrip("/")) or p) + ("" if os.path.isdir(p) else " (not found)")); self.folder.set_tooltip_text(p or None)
        self.filling = True; self.places.remove_all()
        for k, t in self.folders(): self.places.append(k, t)
        self.places.append("?", "Choose Folder…"); self.filling = False
        self.places.set_active(0)

    def ask_folder(self): file_dialog(self.win, folders=True, done=lambda p: (conf.set("desktop", "folder", p), self.show_folder()))

    def folders(self):
        from ..finder.desktop import picture_folder
        mine = picture_folder()
        rows = ([(mine, os.path.basename(mine.rstrip("/")) or mine)] if mine else []) + [(data_path("wallpapers"), "Cheetah Pictures")]
        for p, t in (("/usr/share/backgrounds", "System Pictures"), ("/usr/share/wallpapers", "More Pictures"), (GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_PICTURES), "My Pictures")):
            if p and os.path.isdir(p) and p != GLib.get_home_dir() and p != mine: rows.append((p, t))
        cur = os.path.dirname(conf.get("desktop", "wallpaper"))
        if cur and cur not in [r[0] for r in rows] and os.path.isdir(cur): rows.append((cur, os.path.basename(cur)))
        return rows

    def other(self, c):
        k = c.get_active_id()
        if self.filling or k is None: return
        if k == "?": c.set_active(0); self.ask_folder(); return
        self.load(k)

    def load(self, folder):
        self.stop = token = object(); self.store.clear()
        from ..finder.desktop import pictures
        real, seen = [], set()
        for f in pictures(folder):
            r = os.path.realpath(f)
            if r not in seen: seen.add(r); real.append(f)

        def add(pb, f):
            if self.stop is token: self.store.append([pb, f, os.path.splitext(os.path.basename(f))[0].replace("&", "&amp;")])
            return False

        def work():
            for f in real:
                if self.stop is not token: return
                try: pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(f, 96, 64, True)
                except GLib.Error: continue
                GLib.idle_add(add, pb, f)
        threading.Thread(target=work, daemon=True).start()

    def closed(self): self.stop = object()

    def choose(self, path):
        if path == conf.get("desktop", "wallpaper"): return
        conf.set("desktop", "wallpaper", path); self.now()

    def now(self):
        from ..finder.desktop import picture_path
        p = picture_path()
        self.name.set_text(os.path.splitext(os.path.basename(p))[0] if p else "Plain Color")
        try: self.pic = GdkPixbuf.Pixbuf.new_from_file_at_scale(p, 400, 300, True) if p else None
        except GLib.Error: self.pic = None
        self.well.queue_draw()

    def draw_well(self, w, cr):
        from ..finder.desktop import paint_picture
        W, H = w.get_allocated_width(), w.get_allocated_height()
        cr.rectangle(3, 3, W - 6, H - 6); cr.clip()
        c = Gdk.RGBA(); c.parse(conf.get("desktop", "color")); Gdk.cairo_set_source_rgba(cr, c); cr.paint()
        if self.pic: paint_picture(cr, self.pic, 3, 3, W - 6, H - 6, conf.get("desktop", "mode"))
        cr.reset_clip(); cr.set_line_width(1); cr.set_source_rgba(0, 0, 0, .45); cr.rectangle(2.5, 2.5, W - 5, H - 5); cr.stroke(); cr.set_source_rgba(1, 1, 1, .9); cr.rectangle(1.5, 1.5, W - 3, H - 3); cr.stroke(); cr.set_source_rgba(0, 0, 0, .25); cr.rectangle(.5, .5, W - 1, H - 1); cr.stroke()


class Dock(Pane):
    ident, title, icon = "dock", "Dock", "pref-dock"

    def build(self):
        self.form()
        self.row("Dock size:", self.slide("dock", "size", 24, 96, 2, "Small", "Large"), self.restore("dock", "size"))
        mag = self.check("dock", "magnify", "Magnification:")
        big = self.slide("dock", "magnified", 48, 160, 2, "Min", "Max", width=246)
        f = lambda *a: big.set_sensitive(mag.get_active()); f(); mag.connect("toggled", f)
        self.row(None, vbox(mag, big, spacing=4))
        self.line(); self.form()
        self.row("Position on screen:", self.radios("dock", "position", [("left", "Left"), ("bottom", "Bottom"), ("right", "Right")]))
        self.row("Minimize using:", self.pop("windows", "minimize_effect", [("genie", "Genie Effect"), ("scale", "Scale Effect"), ("none", "No Effect")]))
        self.row("Close windows with:", self.pop("windows", "close_effect", [("fade", "Fade Out"), ("shrink", "Shrink"), ("fall", "Fall Away"), ("off", "Switch Off"), ("none", "No Effect")]))
        self.row(None, vbox(self.check("dock", "every_display", "Show the Dock on every display"), self.check("dock", "autohide", "Automatically hide and show the Dock"), self.check("dock", "bounce", "Bounce icons when opening programs"),
                            self.check("dock", "minimize_into_app", "Minimize windows into their program's icon"), self.check("dock", "indicators", "Show a mark under open programs"), spacing=4))
        self.pack_start(label("Drag programs, files and folders to the Dock to keep them there. Drag them off to remove them.", "aqua-small", x=.5, wrap=True, max_width_chars=70, justify=Gtk.Justification.CENTER), False, False, 0)


class MenuBar(Pane):
    ident, title, icon = "menubar", "Menu Bar", "pref-menubar"

    def build(self):
        self.form()
        self.row("Programs:", self.check("menubar", "global_menu", "Show menus at the top of the screen"), note="Works with GTK and Qt programs. The others keep the menus in their windows.")
        self.row(None, self.check("menubar", "every_display", "Show the menu bar on every display"), note="Icons of programs that run in the background stay on the main display.")
        self.line(); self.form()
        c = self.check("menubar", "clock", "Show the date and time")
        subs = [self.check("menubar", "clock_day", "Show the day of the week"), self.check("menubar", "clock_date", "Show the date"), self.check("menubar", "clock_seconds", "Show seconds"), self.check("menubar", "clock_24h", "Use a 24-hour clock")]
        f = lambda *a: [s.set_sensitive(c.get_active()) for s in subs]; f(); c.connect("toggled", f)
        for s in subs: s.set_margin_start(18)
        self.row("Clock:", vbox(c, *subs, spacing=4))
        self.line(); self.form()
        bat = self.check("menubar", "battery", "Battery, if there is one"); pct = self.check("menubar", "battery_percent", "with the percentage"); pct.set_margin_start(18)
        h = lambda *a: pct.set_sensitive(bat.get_active()); h(); bat.connect("toggled", h)
        self.row("Also show:", vbox(self.check("menubar", "volume", "Volume"), self.check("menubar", "network", "Network"), bat, pct, self.check("menubar", "workspaces", "Workspaces"), self.check("menubar", "clipboard", "Clipboard history"), self.check("menubar", "notifications", "Missed notifications"), spacing=4))
        self.line(); self.form()
        on = self.check("clipboard", "history", "Remember what is copied"); subs = [self.check("clipboard", "paste", "Paste an item as soon as it is chosen"), self.check("clipboard", "keep", "Keep copied text after logging out")]
        f = lambda *a: [s.set_sensitive(on.get_active()) for s in subs]; f(); on.connect("toggled", f)
        for s in subs: s.set_margin_start(18)
        self.row("Clipboard:", vbox(on, *subs, spacing=4), note="Super-V shows the list. Passwords from password managers are left out.")


class ScreenSaver(Pane):
    ident, title, icon = "screensaver", "Screen Saver", "pref-screensaver"
    STYLES = (("paws", "Paw Prints"), ("stars", "Star Field"), ("waves", "Deep Water"), ("clock", "Floating Clock"), ("blank", "Blank Screen"))

    def build(self):
        self.proc, self.start = None, 0
        self.store = Gtk.ListStore(str, str)
        for r in self.STYLES: self.store.append(r)
        t = Gtk.TreeView(model=self.store, headers_visible=False); t.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(xpad=6, ypad=3), text=1))

        def f():
            for r in self.store:
                if r[0] == conf.get("screensaver", "style"): t.get_selection().select_path(r.path)
        f(); self.syncs.append(f)
        t.get_selection().connect("changed", self.picked)
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(170, 190)
        self.stage = Gtk.DrawingArea(); self.stage.set_size_request(310, 194); self.stage.connect("realize", lambda w: w.get_window().ensure_native()); self.stage.connect("map", lambda w: self.preview())
        self.stage.connect("draw", lambda w, cr: (cr.set_source_rgb(0, 0, 0), cr.paint(), False)[-1] if not self.proc else True)
        self.pack_start(hbox(vbox(label("Screen Savers"), (s,), spacing=5), vbox(label("Preview"), self.stage, spacing=5), spacing=18), False, False, 0)
        self.form()
        on = self.check("screensaver", "enabled", "Start when nothing has happened for:")
        mins = self.slide("screensaver", "minutes", 1, 60, 1, fmt=lambda v: "%d minute%s" % (v, "" if v < 2 else "s"))
        g = lambda *a: mins.set_sensitive(on.get_active()); g(); on.connect("toggled", g)
        self.row(None, vbox(on, mins, self.check("screensaver", "lock", "Ask for my password when waking up"), spacing=6))
        self.pack_start(hbox(button("Lock Screen Now", lambda: spawn("cheetah-lock")), button("Hot Corners…", self.corners), None, button("Test", lambda: spawn("cheetah-lock", "--saver", "--no-lock"))), False, False, 0)

    def corners(self):
        """What happens when the pointer is pushed into a corner of the screen."""
        from ..shell.corners import ACTIONS
        g = Gtk.Grid(column_spacing=14, row_spacing=10, halign=Gtk.Align.CENTER)
        pic = Gtk.DrawingArea(); pic.set_size_request(150, 100)

        def draw(w, cr):
            W, H = w.get_allocated_width(), w.get_allocated_height()
            cr.set_source_rgb(.25, .45, .75); cr.rectangle(0, 0, W, H); cr.fill(); cr.set_source_rgb(.93, .94, .96); cr.rectangle(0, 0, W, 8); cr.fill()
            cr.set_source_rgba(0, 0, 0, .5); cr.set_line_width(1); cr.rectangle(.5, .5, W - 1, H - 1); cr.stroke()
        pic.connect("draw", draw)
        g.attach(pic, 1, 0, 1, 2)
        for k, (col, row) in zip(("top_left", "top_right", "bottom_left", "bottom_right"), ((0, 0), (2, 0), (0, 1), (2, 1))):
            c = self.pop("corners", k, ACTIONS); c.set_valign(Gtk.Align.START if row == 0 else Gtk.Align.END); g.attach(c, col, row, 1, 1)
        alert(self.win, "Active Screen Corners", "Choose what happens when you push the pointer into a corner of the screen.", ("Done",), icon="pref-screensaver", extra=g)

    def picked(self, sel):
        m, it = sel.get_selected()
        if it and m[it][0] != conf.get("screensaver", "style"): self.put("screensaver", "style", m[it][0]); self.preview()

    def preview(self):
        self.end()
        if self.start: GLib.source_remove(self.start)

        def go():
            self.start = 0
            if self.stage.get_window() and GLib.find_program_in_path("cheetah-lock"):
                try: self.proc = Gio.Subprocess.new(["cheetah-lock", "--preview", str(self.stage.get_window().get_xid()), conf.get("screensaver", "style")], Gio.SubprocessFlags.NONE)
                except GLib.Error: pass
            return False
        self.start = GLib.timeout_add(150, go)

    def end(self):
        if self.proc: self.proc.send_signal(15); self.proc = None

    def closed(self):
        if self.start: GLib.source_remove(self.start)
        self.end()


class Login(Pane):
    ident, title, icon = "login", "Login Items", "pref-login"

    def build(self):
        from ..autostart import entries
        self.pack_start(label("These open by themselves when you log in."), False, False, 0)
        self.store = Gtk.ListStore(bool, Gio.Icon, str, str, str)           # on, icon, name, file, comment
        t = self.tree = Gtk.TreeView(model=self.store, headers_visible=False, tooltip_column=4)
        r = Gtk.CellRendererToggle(xpad=6); r.connect("toggled", self.toggled); t.append_column(Gtk.TreeViewColumn("", r, active=0))
        c = Gtk.TreeViewColumn(""); p = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR, xpad=4, ypad=2); c.pack_start(p, False); c.add_attribute(p, "gicon", 1); x = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(x, True); c.add_attribute(x, "text", 2); t.append_column(c)
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(460, 250); self.pack_start(s, True, True, 0)
        self.rm = button("Remove", self.remove); t.get_selection().connect("changed", lambda *a: self.pick())
        self.pack_start(hbox(button("Add…", self.add_app), button("Add Command…", self.add_command), self.rm, None), False, False, 0)
        self.line()
        self.pack_start(self.check("welcome", "startup", "Open the welcome window when Cheetah starts"), False, False, 0)
        self.pack_start(self.check("session", "reopen", "Reopen windows when logging back in"), False, False, 0)
        self.pack_start(self.check("session", "confirm_logout", "Ask before logging out, restarting or shutting down"), False, False, 0)
        self.fill(); self.pick()

    def fill(self):
        from ..autostart import entries
        self.store.clear()
        for e in entries(): self.store.append([e.on, e.icon, e.name, e.id, GLib.markup_escape_text(e.comment or e.command)])

    def chosen(self): m, it = self.tree.get_selection().get_selected(); return m[it][3] if it else None

    def pick(self):
        from ..autostart import user_dir
        k = self.chosen(); self.rm.set_sensitive(bool(k) and os.path.exists(os.path.join(user_dir(), k)) and not any(os.path.exists(os.path.join(d, "autostart", k)) for d in GLib.get_system_config_dirs()))

    def toggled(self, r, path):
        from ..autostart import switch
        row = self.store[path]; row[0] = not row[0]; switch(row[3], row[0])

    def add_app(self):
        from .system import choose_app
        from ..autostart import add

        def got(a): add(a.get_name(), a.get_commandline().split(" %")[0], a.get_icon().to_string() if a.get_icon() else ""); self.fill()
        choose_app(self.win, "Which program should open when you log in?", got)

    def add_command(self):
        from ..ui import ask_text
        from ..autostart import add
        ask_text(self.win, "Command to run at login:", "", "Add", lambda t: t.strip() and (add(os.path.basename(t.split()[0]), t.strip(), ""), self.fill()))

    def remove(self):
        from ..autostart import user_dir
        k = self.chosen()
        if k: os.unlink(os.path.join(user_dir(), k)); self.fill()
