"""Shared pieces for Cheetah's own programs: the application class, menus,
windows with a grow box and toolbar, alert sheets and the About panel."""
import os
import signal
import subprocess
import sys

from gi.repository import Gdk, GdkPixbuf, GdkX11, Gio, GLib, Gtk, Pango  # noqa: E402,F401

from . import VERSION, accents, x11  # noqa: E402
from .config import conf  # noqa: E402

MIN = "<Super>m"


def in_cheetah(): return "Cheetah" in os.environ.get("XDG_CURRENT_DESKTOP", "")


def accent(): return conf.get("appearance", "accent")


def accent_rgb(): return accents.get(accent()).rgb


def accent_gel():
    """What is switched on, from top to bottom: light, deep, glow."""
    return accents.get(accent()).gel


def dark(): return bool(conf.get("appearance", "dark"))


def pinstripes(): return bool(conf.get("appearance", "pinstripes"))


def theme_name(): return accents.theme_name(accent(), not pinstripes(), dark())


def ink(): return (.90, .90, .92) if dark() else (0, 0, 0)


def prepare(ident, name, icon):
    """Identify the process to the window manager and session."""
    GLib.set_prgname(ident)
    GLib.set_application_name(name)
    Gdk.set_program_class(name)
    Gtk.Window.set_default_icon_name(icon)
    if not in_cheetah():                      # look right on other desktops too
        s = Gtk.Settings.get_default()
        if s:
            s.set_property("gtk-theme-name", theme_name())
            s.set_property("gtk-icon-theme-name", "Cheetah")
            s.set_property("gtk-font-name", conf.get("appearance", "font"))

            def follow():
                if s.get_property("gtk-theme-name") != theme_name(): s.set_property("gtk-theme-name", theme_name())
            conf.watch(follow)
    if "GTK_OVERLAY_SCROLLING" not in os.environ:
        s = Gtk.Settings.get_default()
        if s: s.set_property("gtk-overlay-scrolling", False)


def build_menu(spec):
    """[("New", "app.new", "<Primary>n"), None, ("Open Recent", [...]), Gio.Menu] -> Gio.Menu"""
    if isinstance(spec, Gio.MenuModel): return spec
    menu, section = Gio.Menu(), Gio.Menu()

    def flush():
        nonlocal section
        if section.get_n_items(): menu.append_section(None, section)
        section = Gio.Menu()
    for e in spec:
        if e is None: flush()
        elif isinstance(e, Gio.MenuModel): flush(); menu.append_section(None, e)
        elif len(e) == 2 and isinstance(e[1], list): section.append_submenu(e[0], build_menu(e[1]))
        elif len(e) == 2 and isinstance(e[1], Gio.MenuModel): section.append_submenu(e[0], e[1])
        else:
            it = Gio.MenuItem.new(e[0], None)
            it.set_detailed_action(e[1])
            if len(e) > 2 and e[2]: it.set_attribute_value("accel", GLib.Variant("s", e[2]))
            section.append_item(it)
    flush()
    return menu


def fill_menu(menu, spec):
    """Replace what is in a live Gio.Menu.  Sections stay at the top level, so they keep their separators."""
    new = build_menu(spec)
    menu.remove_all()
    for i in range(new.get_n_items()): menu.append_item(Gio.MenuItem.new_from_model(new, i))


def popup(widget, spec, event=None):
    """The menu for a right click; spec as in build_menu."""
    m = Gtk.Menu.new_from_model(build_menu(spec)); m.attach_to_widget(widget, None); m.popup_at_pointer(event)
    return m


def add_actions(target, group=None):
    """Every method named act_foo_bar becomes an action foo-bar."""
    group = group or target
    states = getattr(target, "states", {})
    for n in dir(target):
        if not n.startswith("act_"): continue
        name, fn = n[4:].replace("_", "-"), getattr(target, n)
        if name in states:
            v = states[name]
            if isinstance(v, bool):
                a = Gio.SimpleAction.new_stateful(name, None, GLib.Variant("b", v))
                a.connect("activate", lambda a, p, fn=fn: (a.set_state(GLib.Variant("b", not a.get_state().unpack())), fn(a.get_state().unpack())))
            else:
                a = Gio.SimpleAction.new_stateful(name, GLib.VariantType("s"), GLib.Variant("s", v))
                a.connect("activate", lambda a, p, fn=fn: (a.set_state(p), fn(p.unpack())))
        else:
            a = Gio.SimpleAction.new(name, None)
            a.connect("activate", lambda a, p, fn=fn: fn())
        group.add_action(a)


EDIT = ("Edit", [("Undo", "win.undo", "<Primary>z"), ("Redo", "win.redo", "<Primary><Shift>z"), None, ("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"),
                 ("Paste", "win.paste", "<Primary>v"), ("Delete", "win.delete"), ("Select All", "win.select-all", "<Primary>a")])
EDIT_PLAIN = ("Edit", [("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a")])
WINDOW = ("Window", [("Minimize", "win.minimize", MIN), ("Zoom", "win.zoom"), None, ("Bring All to Front", "app.front")])
HELP = ("Help", [("Cheetah Help", "app.help", "F1")])


class App(Gtk.Application):
    """Subclasses set ident, name and icon, and override menus()."""
    ident, name, icon, blurb = "org.cheetah.App", "App", "application-x-executable", ""
    has_preferences = False
    help_topic = ""                           # the section of the help Help › Cheetah Help opens at
    states = {}

    def __init__(self, flags=Gio.ApplicationFlags.FLAGS_NONE):
        super().__init__(application_id=self.ident, flags=flags)
        prepare(self.ident, self.name, self.icon)

    def __init_subclass__(cls, **kw):
        """An error while handling a command line must still answer the program that sent it, or that one waits for ever."""
        super().__init_subclass__(**kw)
        fn = cls.__dict__.get("do_command_line")
        if fn:
            def safe(self, cl):
                try: return fn(self, cl)
                except Exception:
                    import traceback
                    traceback.print_exc()
                    return 1
            cls.do_command_line = safe

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w")]), EDIT_PLAIN, WINDOW, HELP]

    def do_startup(self):
        Gtk.Application.do_startup(self)
        add_actions(self)
        if not self.has_preferences and self.lookup_action("preferences"): self.remove_action("preferences")
        bar = Gio.Menu()
        if not Gtk.Settings.get_default().get_property("gtk-shell-shows-menubar"):
            extra = [("About " + self.name, "app.about"), None]
            if self.has_preferences: extra += [("Preferences…", "app.preferences"), None]
            bar.append_submenu(self.name, build_menu(extra + [("Quit " + self.name, "app.quit", "<Primary>q")]))
        else: self.set_accels_for_action("app.quit", ["<Primary>q"])
        for title, spec in self.menus(): bar.append_submenu(title, build_menu(spec))
        self.set_menubar(bar)

    def act_about(self): about(self.name, self.icon, self.blurb)
    def act_quit(self):
        for w in list(self.get_windows()):
            if hasattr(w, "act_close"):
                w.act_close()
                if getattr(w, "quit_pending", False): return
            else: w.destroy()
        if not self.get_windows(): self.quit()
    def act_preferences(self): pass
    def act_front(self):
        for w in reversed(self.get_windows()): w.present()
    def act_help(self): open_help(self.help_topic)


class Growbox(Gtk.DrawingArea):
    """The ridged corner you drag to resize."""
    def __init__(self):
        super().__init__(halign=Gtk.Align.END, valign=Gtk.Align.END)
        self.set_size_request(15, 15)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.connect("draw", self._draw)
        self.connect("button-press-event", self._press)

    def _draw(self, w, cr):
        cr.set_line_width(1)
        for k in (0, 4, 8):
            cr.set_source_rgba(1, 1, 1, .9); cr.move_to(14.5, 3.5 + k); cr.line_to(3.5 + k, 14.5); cr.stroke()
            cr.set_source_rgba(.42, .42, .45, .9); cr.move_to(14.5, 2.5 + k); cr.line_to(2.5 + k, 14.5); cr.stroke()

    def _press(self, w, e):
        if e.button == 1: self.get_toplevel().begin_resize_drag(Gdk.WindowEdge.SOUTH_EAST, 1, int(e.x_root), int(e.y_root), e.time)
        return True


class Window(Gtk.ApplicationWindow):
    """A document window. Content goes in self.box; act_* methods are actions."""
    states = {}

    def __init__(self, app, title="", w=0, h=0, resizable=True, growbox=True):
        super().__init__(application=app, title=title)
        self.app, self.modified, self.quit_pending = app, False, False
        self.set_show_menubar(True)
        if w: self.set_default_size(w, h)
        self.set_resizable(resizable)
        self.box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.overlay = Gtk.Overlay()
        self.overlay.add(self.box)
        if resizable and growbox:
            self.grow = Growbox()
            self.overlay.add_overlay(self.grow)
            self.connect("window-state-event", lambda w, e: self.grow.set_visible(not e.new_window_state & Gdk.WindowState.FULLSCREEN) and False)
        self.add(self.overlay)
        self.toolbar = None
        self.connect("delete-event", lambda *a: self.on_close())
        add_actions(self)

    def xid(self): return self.get_window().get_xid() if self.get_window() else 0

    # --- standard actions
    def on_close(self): return False          # True keeps the window open
    def act_close(self):
        if not self.on_close(): self.destroy()
    def act_minimize(self): self.iconify()
    def act_zoom(self): self.unmaximize() if self.is_maximized() else self.maximize()
    def _emit(self, *names):
        f = self.get_focus()
        for n in names:
            if f is not None and _has_signal(f, n):
                f.emit(n)
                return True
    def act_cut(self): self._emit("cut-clipboard")
    def act_copy(self): self._emit("copy-clipboard")
    def act_paste(self): self._emit("paste-clipboard")
    def act_select_all(self):
        f = self.get_focus()
        if isinstance(f, Gtk.Editable): f.select_region(0, -1)
        elif isinstance(f, Gtk.TextView): f.emit("select-all", True)
        elif isinstance(f, Gtk.TreeView): f.get_selection().select_all()
        elif isinstance(f, Gtk.Label): f.select_region(0, -1)

    def set_modified(self, on):
        if on == self.modified: return
        self.modified = on
        if self.xid(): x11.set_longs(self.xid(), "_CHEETAH_MODIFIED", [int(on)])

    def enable(self, name, on):
        a = self.lookup_action(name)
        if a: a.set_enabled(on)

    # --- toolbar with the pill button in the title bar
    def add_toolbar(self, visible=True):
        self.toolbar = Toolbar()
        self.box.pack_start(self.toolbar, False, False, 0)
        self.toolbar.set_no_show_all(True)
        self.toolbar.set_visible(visible)
        a = Gio.SimpleAction.new("toggle-toolbar", None)
        a.connect("activate", lambda *x: self.toggle_toolbar())
        self.add_action(a)
        self.connect("realize", lambda w: x11.set_longs(self.xid(), "_CHEETAH_TOOLBAR_PILL", [1]))
        return self.toolbar

    def toggle_toolbar(self): self.toolbar.set_visible(not self.toolbar.get_visible())


def _has_signal(obj, name):
    from gi.repository import GObject
    return GObject.signal_lookup(name, obj.__gtype__) != 0


class Toolbar(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        self.get_style_context().add_class("toolbar")

    def tool(self, icon, label, fn, size=32, tip=None):
        b = big_button(icon, label, fn, size, tip)
        self.pack_start(b, False, False, 0)
        b.show_all()
        return b

    def add_widget(self, w, label=None, end=False):
        if label:
            v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2, valign=Gtk.Align.END)
            w.set_valign(Gtk.Align.CENTER)
            v.pack_start(w, True, True, 0)
            l = Gtk.Label(label=label); l.get_style_context().add_class("aqua-small")
            v.pack_start(l, False, False, 0)
            v.set_margin_bottom(3); v.set_margin_start(6); v.set_margin_end(6)
            w = v
        (self.pack_end if end else self.pack_start)(w, False, False, 0)
        w.show_all()
        return w

    def space(self, expand=True, line=False):
        s = Gtk.Separator(orientation=Gtk.Orientation.VERTICAL) if line else Gtk.Box()
        if line: s.set_margin_start(6); s.set_margin_end(6); s.set_margin_top(4); s.set_margin_bottom(4)
        self.pack_start(s, expand, expand, 0)
        s.show()


def big_button(icon, label, fn, size=32, tip=None):
    b = Gtk.Button(relief=Gtk.ReliefStyle.NONE, can_focus=False)
    b.get_style_context().add_class("big-tool")
    v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
    b.image = Gtk.Image.new_from_icon_name(icon, Gtk.IconSize.INVALID)
    b.image.set_pixel_size(size)
    v.pack_start(b.image, False, False, 0)
    b.text = Gtk.Label(label=label)
    v.pack_start(b.text, False, False, 0)
    b.add(v)
    if fn: b.connect("clicked", lambda w: fn())
    if tip: b.set_tooltip_text(tip)
    return b


def scrolled(child, h=Gtk.PolicyType.AUTOMATIC, v=Gtk.PolicyType.AUTOMATIC, frame=False, corner=False):
    """corner=True leaves room for the grow box under the vertical bar."""
    s = Gtk.ScrolledWindow(hscrollbar_policy=h, vscrollbar_policy=v)
    s.set_overlay_scrolling(False)
    if frame: s.set_shadow_type(Gtk.ShadowType.IN)
    if child: s.add(child)
    for bar, adj in ((s.get_vscrollbar(), s.get_vadjustment()), (s.get_hscrollbar(), s.get_hadjustment())):
        adj.connect("changed", lambda a, b=bar: b.set_sensitive(a.get_upper() > a.get_page_size() + 1))       # an empty track when there is nothing to scroll
    if corner:
        hb, vb = s.get_hscrollbar(), s.get_vscrollbar()
        fix = lambda *a: vb.set_margin_bottom(0 if hb.get_child_visible() and hb.get_visible() and s.get_hadjustment().get_upper() > s.get_hadjustment().get_page_size() + 1 else 15)
        fix()
        s.get_hadjustment().connect("changed", fix)
    return s


def label(text, *classes, x=0, wrap=False, markup=False, select=False, **kw):
    l = Gtk.Label(xalign=x, **kw)
    (l.set_markup if markup else l.set_text)(text)
    for c in classes: l.get_style_context().add_class(c)
    if wrap: l.set_line_wrap(True); l.set_max_width_chars(kw.get("max_width_chars", 46))
    if select: l.set_selectable(True)
    return l


def hbox(*kids, spacing=8, **kw): return _box(Gtk.Orientation.HORIZONTAL, kids, spacing, kw)
def vbox(*kids, spacing=6, **kw): return _box(Gtk.Orientation.VERTICAL, kids, spacing, kw)


def _box(o, kids, spacing, kw):
    m = kw.pop("margin", 0)
    b = Gtk.Box(orientation=o, spacing=spacing, **kw)
    b.set_border_width(m)
    for k in kids:
        if k is None: b.pack_start(Gtk.Box(), True, True, 0)       # a spring
        elif isinstance(k, tuple): b.pack_start(k[0], True, True, 0)
        else: b.pack_start(k, False, False, 0)
    return b


def button(text, fn=None, default=False, width=0):
    b = Gtk.Button(label=text)
    if fn: b.connect("clicked", lambda w: fn())
    if width: b.set_size_request(width, -1)
    if default: b.set_can_default(True); b.get_style_context().add_class("default")
    return b


def app_button(kind, dialog_item=False):
    """A drop-down of the programs that open this kind of file, the present one first."""
    b = Gtk.AppChooserButton(content_type=kind)
    b.set_show_default_item(True)                                # given to the constructor, GTK lists everything twice
    if dialog_item: b.set_show_dialog_item(True)
    m, now = b.get_model(), Gio.AppInfo.get_default_for_type(kind, False)
    for row in list(m):                                          # hidden launchers repeat a program under the same name
        a = row[0]
        if a and not a.should_show() and not (now and a.get_id() == now.get_id()): m.remove(row.iter)
    return b


def themed_icon(name, size):
    i = Gtk.Image()
    i.set_from_gicon(name, Gtk.IconSize.DIALOG) if isinstance(name, Gio.Icon) else i.set_from_icon_name(name, Gtk.IconSize.DIALOG)
    i.set_pixel_size(size)
    return i


def mask_icon(cr, widget, name, x, y, size):
    """Paint a themed icon's shape in the current colour. False if there is none."""
    info = Gtk.IconTheme.get_default().lookup_icon_for_scale(name, size, widget.get_scale_factor(), Gtk.IconLookupFlags.FORCE_SIZE)
    try: surface = info.load_surface(None) if info else None
    except GLib.Error: surface = None
    if surface: cr.mask_surface(surface, x, y)
    return surface is not None


def alert(parent, text, detail="", buttons=("OK",), done=None, icon="dialog-warning-aqua", default=None, extra=None):
    """A sheet (or plain alert without a parent). buttons run left to right and
    the last is the default; done receives the label that was clicked."""
    d = Gtk.Dialog(transient_for=parent, modal=True, title="")
    d.set_resizable(False)
    d.set_skip_taskbar_hint(bool(parent))
    app_icon = Gtk.Window.get_default_icon_name()
    pic = Gtk.Overlay()
    pic.add(themed_icon(icon, 56))
    if app_icon and icon.startswith("dialog-warning"):
        badge = themed_icon(app_icon, 26); badge.set_halign(Gtk.Align.END); badge.set_valign(Gtk.Align.END)
        pic.add_overlay(badge)
    pic.set_valign(Gtk.Align.START)
    msg = vbox(label(text, "aqua-strong", wrap=True, max_width_chars=48, width_chars=36), spacing=8)
    if detail: msg.pack_start(label(detail, "aqua-small", wrap=True, max_width_chars=54), False, False, 0)
    if extra: msg.pack_start(extra, False, False, 4)
    row = hbox(pic, (msg,), spacing=16)
    row.set_margin_start(22); row.set_margin_end(22); row.set_margin_top(18); row.set_margin_bottom(14)
    d.get_content_area().pack_start(row, True, True, 0)
    default = default or buttons[-1]
    for i, b in enumerate(buttons):
        w = d.add_button(b, i + 1)
        if b == default: w.set_can_default(True); w.get_style_context().add_class("default"); d.set_default_response(i + 1)

    def resp(dlg, r):
        name = buttons[r - 1] if 1 <= r <= len(buttons) else ("Cancel" if "Cancel" in buttons else None)
        dlg.hide()
        try:
            if done: done(name)                    # before destroy(), which empties any entry in extra
        finally: dlg.destroy()
    d.connect("response", resp)
    d.show_all()
    d.present()
    return d


def ask_text(parent, text, value="", ok="OK", done=None, secret=False, detail=""):
    e = Gtk.Entry(text=value, activates_default=True, visibility=not secret)
    alert(parent, text, detail, ("Cancel", ok), lambda b: done(e.get_text()) if b == ok and done else None, icon="dialog-password" if secret else "dialog-question", extra=e)
    e.grab_focus()
    return e


def file_dialog(parent, save=False, title=None, folder=None, name=None, folders=False, filters=(), many=False, done=None):
    A = Gtk.FileChooserAction
    d = Gtk.FileChooserDialog(title=title or ("Save" if save else "Open"), transient_for=parent, modal=True,
                              action=A.SAVE if save else A.SELECT_FOLDER if folders else A.OPEN)
    d.add_button("Cancel", Gtk.ResponseType.CANCEL)
    ok = d.add_button("Save" if save else "Choose" if folders else "Open", Gtk.ResponseType.OK)
    ok.get_style_context().add_class("default")
    d.set_default_response(Gtk.ResponseType.OK)
    d.set_default_size(640, 420)
    d.set_select_multiple(many)
    if save: d.set_do_overwrite_confirmation(True)
    if folder: d.set_current_folder(folder)
    if name: d.set_current_name(name)
    for title_, pats in filters:
        f = Gtk.FileFilter(); f.set_name(title_)
        for p in pats: (f.add_mime_type if "/" in p else f.add_pattern)(p)
        d.add_filter(f)

    def resp(dlg, r):
        out = dlg.get_filenames() if many else dlg.get_filename()
        dlg.destroy()
        if r == Gtk.ResponseType.OK and out and done: done(out)
    d.connect("response", resp)
    d.show_all()
    return d


_about = {}


def about(name, icon, blurb="", version=VERSION):
    """The classic small About panel."""
    if name in _about: _about[name].present(); return
    w = Gtk.Window(title="", type_hint=Gdk.WindowTypeHint.DIALOG, resizable=False)
    w.set_position(Gtk.WindowPosition.CENTER)
    v = vbox(themed_icon(icon, 96), label(name, "title-2", x=.5), label("Version " + version, "aqua-small", x=.5), spacing=6, margin=22)
    if blurb: v.pack_start(label(blurb, "aqua-small", x=.5, wrap=True, max_width_chars=38, justify=Gtk.Justification.CENTER), False, False, 6)
    v.pack_start(label("Part of the Cheetah desktop", "aqua-small", "dim-label", x=.5), False, False, 0)
    w.set_size_request(290, -1)
    w.add(v)
    w.connect("destroy", lambda *a: _about.pop(name, None))
    w.connect("key-press-event", lambda _, e: e.keyval == Gdk.KEY_Escape and w.destroy())
    _about[name] = w
    w.show_all()
    x11.set_longs(w.get_window().get_xid(), "_NET_WM_STATE", [x11.atom("_NET_WM_STATE_SKIP_TASKBAR")], "ATOM")


def open_help(topic=""):
    """Cheetah's help, in Help Viewer rather than a web browser."""
    if not spawn("cheetah-help-viewer", *([topic] if topic else [])):
        alert(None, "Help Viewer could not be opened.", "The help is in %s." % __import__("cheetah").data_path("help", "index.html"))


def real_font(text):
    """“Monaco,DejaVu Sans Mono 10” as a font chooser wants it: the first of the names that is installed."""
    d = Pango.FontDescription(text)
    have = {f.get_name().casefold(): f.get_name() for f in Gtk.Label().get_pango_context().list_families()}
    names = [n.strip() for n in (d.get_family() or "").split(",") if n.strip()]
    d.set_family(next((have[n.casefold()] for n in names if n.casefold() in have), "Sans"))
    return d.to_string()


def see_through(win, draw):
    """A window with transparent parts, painted by draw(widget, cairo context). While
    nothing blends windows (effects are off), it is cut to its outline instead."""
    import cairo
    win.set_app_paintable(True)
    win.set_visual(win.get_screen().get_rgba_visual() or win.get_screen().get_system_visual())
    cut = [None]

    def paint(w, cr):
        if w.get_screen().is_composited():
            if cut[0] is not None: cut[0] = None; w.get_window().shape_combine_region(None, 0, 0)
            return draw(w, cr)
        size = w.get_allocated_width(), w.get_allocated_height()
        s, m = cairo.ImageSurface(cairo.FORMAT_ARGB32, *size), cairo.ImageSurface(cairo.FORMAT_ARGB32, *size)
        r = draw(w, cairo.Context(s))
        c = cairo.Context(m)
        for _ in range(2): c.set_source_surface(s); c.paint()       # so that thin glass counts, but soft shadows do not
        region = Gdk.cairo_region_create_from_surface(m)
        if cut[0] is None or not cut[0].equal(region): cut[0] = region; w.get_window().shape_combine_region(region, 0, 0)
        cr.set_source_rgb(.82, .86, .92); cr.paint(); cr.set_source_surface(s); cr.paint()
        return r
    win.connect("draw", paint)
    win.get_screen().connect("composited-changed", lambda *a: win.queue_draw())


def spawn(*argv, cwd=None):
    """Start a program that outlives us. False if it is not installed."""
    try:
        subprocess.Popen(argv, cwd=cwd or os.path.expanduser("~"), start_new_session=True, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return True
    except OSError as e:
        print("cannot start %s: %s" % (argv[0], e), file=sys.stderr)
        return False


def run_async(argv, done=None, stdin=None):
    """Run a command, then done(exit status, stdout, stderr) on the main loop."""
    f = Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_PIPE
    if stdin is not None: f |= Gio.SubprocessFlags.STDIN_PIPE
    try: p = Gio.Subprocess.new(list(argv), f)
    except GLib.Error as e:
        if done: GLib.idle_add(lambda: done(127, "", e.message) and False)
        return None

    def finish(proc, res):
        try: _, out, err = proc.communicate_utf8_finish(res)
        except GLib.Error as e: out, err = "", e.message
        if done: done(proc.get_exit_status() if proc.get_if_exited() else -1, out or "", err or "")
    p.communicate_utf8_async(stdin, None, finish)
    return p


def human_size(n):
    if n < 1000: return "%d bytes" % n if n != 1 else "1 byte"
    for u in ("KB", "MB", "GB", "TB", "PB"):
        n /= 1000.0
        if n < 1000: return "%.*f %s" % (0 if n >= 100 else 1, n, u)
    return "%.1f EB" % n


def first_weekday():
    """The day weeks begin with where the user lives: 0 is Monday, 6 Sunday."""
    global _weekday
    if _weekday is None:
        try:
            a, b = subprocess.run(["locale", "week-1stday", "first_weekday"], capture_output=True, text=True, timeout=2).stdout.split()
            _weekday = ((6 if a == "19971130" else 0) + int(b) - 1) % 7
        except (OSError, ValueError, subprocess.SubprocessError): _weekday = 0
    return _weekday


_weekday = None


def rounded(cr, x, y, w, h, r):
    from math import pi
    cr.new_sub_path()
    cr.arc(x + w - r, y + r, r, -pi / 2, 0); cr.arc(x + w - r, y + h - r, r, 0, pi / 2)
    cr.arc(x + r, y + h - r, r, pi / 2, pi); cr.arc(x + r, y + r, r, pi, 1.5 * pi)
    cr.close_path()


def css(text, screen=True):
    p = Gtk.CssProvider()
    p.load_from_data(text.encode())
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), p, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
    return p


def run(app):
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    sys.exit(app.run(sys.argv))
