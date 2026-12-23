"""Grab: pictures of the screen.

cheetah-grab                    the window with every choice
cheetah-grab --screen           save the whole screen on the Desktop
cheetah-grab --window           save the front window
cheetah-grab --selection        drag over a part of the screen
cheetah-grab --copy …           put it on the clipboard instead
cheetah-grab --delay SECONDS …"""
import os


import cairo

from .. import x11
from ..config import conf
from ..ui import App, Gdk, GdkPixbuf, Gio, GLib, Gtk, Window, alert, button, file_dialog, hbox, label, run, spawn, themed_icon, vbox


def root(): return Gdk.get_default_root_window()


def screen_pixbuf(rect=None, pointer=False):
    r = root()
    W, H = r.get_width(), r.get_height()
    pb = Gdk.pixbuf_get_from_window(r, 0, 0, W, H)
    k = pb.get_width() / W
    if pointer:
        cur = Gdk.Cursor.new_from_name(Gdk.Display.get_default(), "default")
        img = cur.get_image() if cur else None
        if img:
            _, x, y, _ = r.get_device_position(Gdk.Display.get_default().get_default_seat().get_pointer())
            hx, hy = int(img.get_option("x_hot") or 0), int(img.get_option("y_hot") or 0)
            x, y = int(x * k) - hx, int(y * k) - hy
            a, b = max(0, x), max(0, y); w, h = min(img.get_width() + x - a, pb.get_width() - a), min(img.get_height() + y - b, pb.get_height() - b)
            if w > 0 and h > 0: img.composite(pb, a, b, w, h, x, y, 1, 1, GdkPixbuf.InterpType.NEAREST, 255)
    if rect:
        x, y, w, h = rect
        x0, y0 = max(0, x), max(0, y); x1, y1 = min(W, x + w), min(H, y + h)
        if x1 - x0 < 1 or y1 - y0 < 1: return None
        pb = pb.new_subpixbuf(int(x0 * k), int(y0 * k), int((x1 - x0) * k), int((y1 - y0) * k)).copy()
    return pb


def frame_rect(xid):
    f = (x11.get(xid, "_CHEETAH_FRAME") or [xid])[0]
    g = x11.geometry(f)
    return g and tuple(g[:4])


def windows():
    """Client windows, topmost first."""
    out = []
    for w in reversed(x11.get(x11.root, "_NET_CLIENT_LIST_STACKING") or []):
        st = x11.get(w, "_NET_WM_STATE") or []
        if x11.atom("_NET_WM_STATE_HIDDEN") in st: continue
        r = frame_rect(w)
        if r: out.append((w, r))
    return out


def round_top(pb, r=6):
    """Clear the corners, where the desktop shows beside a window's rounded title."""
    s = Gdk.cairo_surface_create_from_pixbuf(pb, 1, None)
    w, h = pb.get_width(), pb.get_height()
    d = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h); cr = cairo.Context(d)
    cr.arc(r, r, r, 3.14159, 4.71239); cr.arc(w - r, r, r, 4.71239, 6.28319); cr.line_to(w, h); cr.line_to(0, h); cr.close_path()
    cr.set_source_surface(s, 0, 0); cr.fill()
    return Gdk.pixbuf_get_from_surface(d, 0, 0, w, h)


def next_name():
    folder = os.path.expanduser(conf.get("grab", "folder", "")) or GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DESKTOP) or GLib.get_home_dir()
    if not os.path.isdir(folder): folder = GLib.get_home_dir()
    n = 1
    while os.path.exists(os.path.join(folder, "Picture %d.png" % n)): n += 1
    return os.path.join(folder, "Picture %d.png" % n)


def shutter():
    if conf.get("sound", "event_sounds"): spawn("canberra-gtk-play", "-i", "camera-shutter") if GLib.find_program_in_path("canberra-gtk-play") else None


class Chooser(Gtk.Window):
    """The whole screen, dimmed: drag for a part, or press Space and click a window."""

    def __init__(self, done, window=False):
        super().__init__(type=Gtk.WindowType.POPUP)
        self.done, self.by_window, self.a, self.b, self.moving = done, window, None, None, None
        self.wins = windows()
        self.pb = screen_pixbuf()
        w, h = root().get_width(), root().get_height()
        self.shot = Gdk.cairo_surface_create_from_pixbuf(self.pb, round(self.pb.get_width() / w), None)
        self.move(0, 0); self.resize(w, h); self.set_app_paintable(True)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK | Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.KEY_PRESS_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("button-release-event", self.release), ("motion-notify-event", self.motion), ("key-press-event", self.key)): self.connect(s, f)
        self.show()
        x11.set_longs(self.get_window().get_xid(), "_CHEETAH_NO_SHADOW", [1])
        self.p = (0, 0)
        self.tries = 0
        self.grab()

    def grab(self):
        """A menu or shortcut may still hold the keyboard, so try for a moment."""
        seat = Gdk.Display.get_default().get_default_seat()
        cur = Gdk.Cursor.new_from_name(self.get_display(), "crosshair")
        if seat.grab(self.get_window(), Gdk.SeatCapabilities.ALL, True, cur, None, None, None) == Gdk.GrabStatus.SUCCESS: return False
        self.tries += 1
        if self.tries > 25: self.finish(None); return False
        if self.tries == 1: GLib.timeout_add(60, self.grab)
        return self.tries > 1

    def rect(self):
        if self.by_window:
            for w, (x, y, ww, h) in self.wins:
                if x <= self.p[0] < x + ww and y <= self.p[1] < y + h: return x, y, ww, h
            return None
        if not self.a: return None
        (x0, y0), (x1, y1) = self.a, self.b
        return min(x0, x1), min(y0, y1), abs(x1 - x0), abs(y1 - y0)

    def draw(self, w, cr):
        cr.set_source_surface(self.shot, 0, 0); cr.paint()
        r = self.rect()
        W, H = self.get_allocated_width(), self.get_allocated_height()
        cr.set_fill_rule(cairo.FILL_RULE_EVEN_ODD); cr.rectangle(0, 0, W, H)
        if r: cr.rectangle(*r)
        cr.set_source_rgba(0, 0, .04, .38); cr.fill()
        if r:
            cr.set_source_rgb(1, 1, 1); cr.set_line_width(1); cr.rectangle(r[0] + .5, r[1] + .5, r[2] - 1, r[3] - 1); cr.stroke()
            self.tag(cr, "%d × %d" % (r[2], r[3]), min(r[0] + r[2] + 6, W - 90), min(r[1] + r[3] + 18, H - 8))
        else: self.tag(cr, "Click a window. Space selects a part instead." if self.by_window else "Drag over what you want. Space selects a window, Escape cancels.", W / 2 - 190, 60)

    def tag(self, cr, t, x, y):
        from ..ui import rounded
        cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(12); e = cr.text_extents(t)
        rounded(cr, x - 7, y - 14, e.x_advance + 14, 20, 5); cr.set_source_rgb(1, 1, .8); cr.fill_preserve(); cr.set_source_rgba(0, 0, 0, .5); cr.set_line_width(1); cr.stroke()
        cr.set_source_rgb(0, 0, 0); cr.move_to(x, y); cr.show_text(t)

    def press(self, w, e):
        if e.button != 1: self.finish(None); return True
        if not self.by_window: self.a = self.b = (e.x, e.y)
        return True

    def motion(self, w, e):
        if self.a and e.state & Gdk.ModifierType.BUTTON1_MASK:
            if self.moving: dx, dy = e.x - self.p[0], e.y - self.p[1]; self.a, self.b = (self.a[0] + dx, self.a[1] + dy), (self.b[0] + dx, self.b[1] + dy)
            else: self.b = (e.x, e.y)
        self.p = (e.x, e.y); self.queue_draw()
        return True

    def release(self, w, e):
        r = self.rect()
        if r and r[2] >= 3 and r[3] >= 3: self.finish(tuple(int(v) for v in r))
        else: self.a = None; self.queue_draw()
        return True

    def key(self, w, e):
        if e.keyval == Gdk.KEY_Escape: self.finish(None)
        elif e.keyval == Gdk.KEY_space: self.by_window = not self.by_window; self.a = None; self.queue_draw()
        return True

    def finish(self, r):
        Gdk.Display.get_default().get_default_seat().ungrab()
        self.hide()
        pb = None
        if r:
            W, H = root().get_width(), root().get_height()
            k = self.pb.get_width() / W
            x0, y0, x1, y1 = max(0, r[0]), max(0, r[1]), min(W, r[0] + r[2]), min(H, r[1] + r[3])
            pb = self.pb.new_subpixbuf(int(x0 * k), int(y0 * k), int((x1 - x0) * k), int((y1 - y0) * k)).copy()
            if self.by_window: pb = round_top(pb)
        self.destroy()
        self.done(pb)


class Shot(Window):
    """An untitled picture waiting to be saved."""

    def __init__(self, app, pb):
        k = min(1, 640 / pb.get_width(), 420 / pb.get_height())
        super().__init__(app, "Untitled", growbox=False, resizable=False)
        self.pb = pb
        im = Gtk.Image.new_from_pixbuf(pb.scale_simple(max(1, int(pb.get_width() * k)), max(1, int(pb.get_height() * k)), GdkPixbuf.InterpType.BILINEAR))
        im.set_margin_top(12); im.set_margin_start(12); im.set_margin_end(12)
        self.box.pack_start(im, True, True, 0)
        self.box.pack_start(hbox(label("%d × %d pixels" % (pb.get_width(), pb.get_height()), "aqua-small"), None, button("Copy", self.act_copy), button("Save…", self.act_save, default=True), margin=12), False, False, 0)
        self.set_modified(True); self.show_all()
        self.set_modified(False); self.connect("map", lambda *a: self.set_modified(True))

    def act_copy(self): c = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD); c.set_image(self.pb); c.store()

    def act_save(self, then=None):
        n = next_name()

        def go(p):
            if not os.path.splitext(p)[1]: p += ".png"
            kind = {".jpg": "jpeg", ".jpeg": "jpeg"}.get(os.path.splitext(p)[1].lower(), "png")
            try: self.pb.savev(p, kind, [], [])
            except GLib.Error as e: alert(self, "The picture could not be saved.", e.message); return
            self.set_modified(False); self.destroy()
        file_dialog(self, save=True, folder=os.path.dirname(n), name=os.path.basename(n), done=go)

    def on_close(self):
        self.quit_pending = False
        if not self.modified: return False
        self.quit_pending = True

        def go(b):
            self.quit_pending = False
            if b == "Don't Save": self.destroy()
            elif b == "Save": self.act_save()
        alert(self, "Do you want to save this picture?", "", ("Don't Save", "Cancel", "Save"), go)
        return True


class Panel(Window):
    states = {"pointer": conf.get("grab", "pointer", False)}

    def __init__(self, app):
        super().__init__(app, "Grab", resizable=False)
        self.delay = Gtk.ComboBoxText()
        for k, t in ((0, "Now"), (3, "In 3 seconds"), (5, "In 5 seconds"), (10, "In 10 seconds")): self.delay.append(str(k), t)
        self.delay.set_active(0)
        self.ptr = Gtk.CheckButton(label="Include the pointer", active=conf.get("grab", "pointer", False)); self.ptr.connect("toggled", lambda b: conf.set("grab", "pointer", b.get_active()))
        self.kind = Gtk.ComboBoxText()
        for k, t in (("screen", "The whole screen"), ("selection", "A part of the screen"), ("window", "A window")): self.kind.append(k, t)
        self.kind.set_active(0)
        g = Gtk.Grid(column_spacing=10, row_spacing=10)
        g.attach(label("Capture:", x=1), 0, 0, 1, 1); g.attach(self.kind, 1, 0, 1, 1); g.attach(label("When:", x=1), 0, 1, 1, 1); g.attach(self.delay, 1, 1, 1, 1); g.attach(self.ptr, 1, 2, 1, 1)
        self.box.pack_start(hbox(themed_icon("cheetah-grab", 64), (g,), spacing=18, margin=18), True, True, 0)
        self.box.pack_start(hbox(None, button("Cancel", self.destroy), button("Capture", self.go, default=True), margin=14), False, False, 0)
        self.show_all()

    def go(self):
        kind, delay = self.kind.get_active_id(), int(self.delay.get_active_id())
        self.hide()
        GLib.timeout_add(max(350, delay * 1000), lambda: self.app.capture(kind, self.got, conf.get("grab", "pointer", False)) and False)

    def got(self, pb):
        if pb is None: self.show(); return
        shutter(); Shot(self.app, pb).present(); self.destroy()


class Grab(App):
    ident, name, icon, blurb = "org.cheetah.Grab", "Grab", "cheetah-grab", "Takes pictures of the screen."
    help_topic = "apps"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE | Gio.ApplicationFlags.NON_UNIQUE)

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w"), ("Save…", "win.save", "<Primary>s")]), ("Edit", [("Copy", "win.copy", "<Primary>c")]),
                ("Capture", [("Selection", "app.take::selection", "<Primary><Shift>a"), ("Window", "app.take::window", "<Primary><Shift>w"), ("Screen", "app.take::screen", "<Primary>z"), ("Timed Screen", "app.take::timed", "<Primary><Shift>z")])]

    states = {"take": ""}

    def act_take(self, kind):
        [w.hide() for w in self.get_windows() if isinstance(w, Panel)]
        self.hold()

        def got(pb):
            if pb: shutter(); Shot(self, pb).present()
            [w.show() if pb is None else w.destroy() for w in self.get_windows() if isinstance(w, Panel)]; self.release()
        if kind == "timed": GLib.timeout_add_seconds(10, lambda: self.capture("screen", got, True) and False)      # time to open a menu
        else: GLib.timeout_add(350, lambda: self.capture(kind, got) and False)

    def capture(self, kind, done, pointer=False):
        if kind == "screen": done(screen_pixbuf(pointer=pointer))
        else: Chooser(done, window=kind == "window")

    def do_command_line(self, cl):
        a = cl.get_arguments()[1:]
        delay = 0
        if "--delay" in a:
            i = a.index("--delay")
            try: delay = max(0, float(a[i + 1]))
            except (IndexError, ValueError): pass
        if "-h" in a or "--help" in a: print(__doc__); return 0
        kind = next((k for k in ("screen", "window", "selection") if "--" + k in a), None)
        if not kind: Panel(self).present(); return 0
        self.hold()

        def got(pb):
            if pb is not None: self.keep(pb, "--copy" in a)
            else: self.release()

        def go():
            if kind == "window":                                     # the shortcut means the front window
                act = (x11.get(x11.root, "_NET_ACTIVE_WINDOW") or [0])[0]
                r = act and act != x11.root and frame_rect(act)
                got(round_top(screen_pixbuf(r)) if r else screen_pixbuf())
            else: self.capture(kind, got, conf.get("grab", "pointer", False))
            return False
        GLib.timeout_add(int(max(.12, delay) * 1000), go)
        return 0

    def keep(self, pb, copy):
        shutter()
        if copy:
            c = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD); c.set_image(pb); c.set_can_store(None); c.store()
            GLib.timeout_add_seconds(1, lambda: self.release() and False); return
        p = next_name()
        try: pb.savev(p, "png", ["tEXt::Software"], ["Cheetah Grab"])
        except GLib.Error as e: alert(None, "The picture could not be saved.", e.message, done=lambda b: self.release()); return
        self.tell(p); self.release()

    def tell(self, p):
        try:
            Gio.bus_get_sync(Gio.BusType.SESSION, None).call_sync("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
                GLib.Variant("(susssasa{sv}i)", ("Grab", 0, "cheetah-grab", os.path.basename(p), "Saved in “%s”." % os.path.basename(os.path.dirname(p)), [], {"image-path": GLib.Variant("s", p)}, 4000)), None, 0, 1000, None)
        except GLib.Error: pass


def main(): run(Grab())


if __name__ == "__main__": main()
