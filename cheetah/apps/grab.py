"""Grab: pictures and movies of the screen.

cheetah-grab                    the window with every choice
cheetah-grab --screen           save the whole screen in Pictures/screenshots
cheetah-grab --window           save the front window
cheetah-grab --selection        drag over a part of the screen
cheetah-grab --copy …           put it on the clipboard instead
cheetah-grab --delay SECONDS …
cheetah-grab --record           the window, set to make a movie; or stop the movie being made
cheetah-grab --record --screen  start at once (also --window and --selection)"""
import os

import cairo

from .. import recorder, x11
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
    """A window with its title bar, without a shadow it draws itself."""
    g = x11.geometry(xid)
    if not g: return None
    out, own = (x11.get(xid, "_NET_FRAME_EXTENTS") or [0] * 4)[:4], (x11.get(xid, "_GTK_FRAME_EXTENTS") or [0] * 4)[:4]
    l, r, t, b = (a - c for a, c in zip(out, own))
    return g[0] - l, g[1] - t, g[2] + l + r, g[3] + t + b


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


def folder_for(what="Picture"):
    """Where the pictures go: the folder that was chosen, or screenshots in Pictures. Movies go on the Desktop unless one was chosen."""
    home, D = GLib.get_home_dir(), GLib.UserDirectory
    chosen = os.path.expanduser(conf.get("grab", "folder"))
    if chosen: return chosen
    if what != "Picture": return GLib.get_user_special_dir(D.DIRECTORY_DESKTOP) or home
    pics = GLib.get_user_special_dir(D.DIRECTORY_PICTURES)
    if not pics or os.path.realpath(pics) == os.path.realpath(home): pics = os.path.join(home, "Pictures")
    return os.path.join(pics, "screenshots")


def next_name(what="Picture", end=".png"):
    folder = folder_for(what)
    try: os.makedirs(folder, exist_ok=True)
    except OSError: folder = GLib.get_home_dir()
    n = 1
    while os.path.exists(os.path.join(folder, "%s %d%s" % (what, n, end))): n += 1
    return os.path.join(folder, "%s %d%s" % (what, n, end))


def shutter():
    if conf.get("sound", "event_sounds"): spawn("canberra-gtk-play", "-i", "camera-shutter") if GLib.find_program_in_path("canberra-gtk-play") else None


class Chooser(Gtk.Window):
    """The whole screen, dimmed: drag for a part, or press Space and click a window.
    done gets the picture, or for a movie the place."""

    def __init__(self, done, window=False, movie=False):
        super().__init__(type=Gtk.WindowType.POPUP)
        self.movie = movie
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
        if self.movie: self.destroy(); self.done(r); return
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


class Outline(Gtk.Window):
    """A thin red line around the part of the screen that is being recorded. Clicks go through it."""

    def __init__(self, rect):
        super().__init__(type=Gtk.WindowType.POPUP)
        x, y, w, h = rect; b = 3
        self.set_app_paintable(True); self.move(x - b, y - b); self.resize(w + 2 * b, h + 2 * b)
        self.connect("draw", lambda s, cr: (cr.set_source_rgb(.87, .13, .10), cr.paint()) and True)
        self.realize()
        ring = cairo.Region(cairo.RectangleInt(0, 0, w + 2 * b, h + 2 * b)); ring.subtract(cairo.RectangleInt(b, b, w, h))
        self.get_window().shape_combine_region(ring, 0, 0); self.get_window().input_shape_combine_region(cairo.Region(), 0, 0)
        x11.set_longs(self.get_window().get_xid(), "_CHEETAH_NO_SHADOW", [1])
        self.show()


class Panel(Window):
    states = {"pointer": conf.get("grab", "pointer")}

    def __init__(self, app, movie=False):
        super().__init__(app, "Grab", resizable=False)
        self.delay = Gtk.ComboBoxText()
        for k, t in ((0, "Now"), (3, "In 3 seconds"), (5, "In 5 seconds"), (10, "In 10 seconds")): self.delay.append(str(k), t)
        self.delay.set_active(0)
        self.ptr = Gtk.CheckButton(label="Include the pointer", active=conf.get("grab", "pointer")); self.ptr.connect("toggled", lambda b: conf.set("grab", "pointer", b.get_active()))
        self.kind = Gtk.ComboBoxText()
        for k, t in (("screen", "The whole screen"), ("selection", "A part of the screen"), ("window", "A window")): self.kind.append(k, t)
        self.kind.set_active(0)
        self.picture = Gtk.RadioButton(label="Picture"); self.movie = Gtk.RadioButton(label="Movie", group=self.picture, active=movie)
        self.sound = Gtk.ComboBoxText()
        for k, t in recorder.SOUNDS: self.sound.append(k, t)
        self.sound.set_active_id(conf.get("grab", "sound") if conf.get("grab", "sound") in dict(recorder.SOUNDS) else "none"); self.sound.connect("changed", lambda c: conf.set("grab", "sound", c.get_active_id()))
        self.ok = button("Capture", self.go, default=True)
        self.note = label("To stop, click the red timer in the menu bar.", "aqua-small", "dim-label", x=0)
        g = Gtk.Grid(column_spacing=10, row_spacing=10)
        sound = label("Sound:", x=1)
        for n, (t, w) in enumerate((("Make:", hbox(self.picture, self.movie, spacing=14)), ("Capture:", self.kind), ("When:", self.delay), (sound, self.sound), (None, self.ptr), (None, self.note))):
            if t: g.attach(label(t, x=1) if isinstance(t, str) else t, 0, n, 1, 1)
            g.attach(w, 1, n, 1, 1)

        def kind(*a):
            on = self.movie.get_active()
            for w in (sound, self.sound): w.set_sensitive(on)
            self.note.set_opacity(1 if on else 0); self.ok.set_label("Record" if on else "Capture")
        self.movie.connect("toggled", kind); kind()
        self.box.pack_start(hbox(themed_icon("cheetah-grab", 64), (g,), spacing=18, margin=18), True, True, 0)
        self.box.pack_start(hbox(None, button("Cancel", self.destroy), self.ok, margin=14), False, False, 0)
        self.show_all()

    def go(self):
        kind, delay = self.kind.get_active_id(), int(self.delay.get_active_id())
        self.hide()
        if self.movie.get_active(): GLib.timeout_add(350, lambda: self.app.record(kind, delay, lambda ok: self.destroy() if ok else self.show()) and False); return
        GLib.timeout_add(max(350, delay * 1000), lambda: self.app.capture(kind, self.got, conf.get("grab", "pointer")) and False)

    def got(self, pb):
        if pb is None: self.show(); return
        shutter(); Shot(self.app, pb).present(); self.destroy()


class Grab(App):
    ident, name, icon, blurb = "org.cheetah.Grab", "Grab", "cheetah-grab", "Takes pictures and movies of the screen."
    help_topic = "apps"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE | Gio.ApplicationFlags.NON_UNIQUE)

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w"), ("Save…", "win.save", "<Primary>s")]), ("Edit", [("Copy", "win.copy", "<Primary>c")]),
                ("Capture", [("Selection", "app.take::selection", "<Primary><Shift>a"), ("Window", "app.take::window", "<Primary><Shift>w"), ("Screen", "app.take::screen", "<Primary>z"), ("Timed Screen", "app.take::timed", "<Primary><Shift>z"), None,
                             ("Record Selection", "app.film::selection"), ("Record Window", "app.film::window"), ("Record Screen", "app.film::screen"), ("Stop Recording", "app.stop", "<Primary><Shift>s")])]

    states = {"take": "", "film": ""}
    recording = None

    def act_film(self, kind):
        ps = [w for w in self.get_windows() if isinstance(w, Panel)]
        for w in ps: w.hide()
        self.hold()
        GLib.timeout_add(350, lambda: self.record(kind, 0, lambda ok: ([w.destroy() if ok else w.show() for w in ps], self.release())) and False)

    def act_stop(self):
        if self.recording: self.recording.stop()

    def record(self, kind, delay, begun):
        """Choose the place, wait, and record it. begun(False) if it came to nothing."""
        if self.recording: begun(False); return

        def place(r):
            W, H = root().get_width(), root().get_height()
            k = root().get_scale_factor()                            # GStreamer counts the screen's own pixels
            r = r and recorder.even([v * k for v in r], W * k, H * k)
            if not r: begun(False); return
            GLib.timeout_add(max(120, int(delay * 1000)), lambda: start(r) and False)

        def start(r):
            line = Outline([v // root().get_scale_factor() for v in r]) if (r[2], r[3]) < (root().get_width() - 1, root().get_height() - 1) else None

            def done(path, error):
                self.recording = None
                if line: line.destroy()
                if error: alert(None, "The recording was stopped.", error, done=lambda b: self.release())
                else: self.tell(path, False); self.release()
            try: fmt = recorder.pick_format(); self.recording = recorder.Recorder(next_name("Movie", fmt[0]), r, conf.get("grab", "pointer"), fmt, conf.get("grab", "sound"), done)
            except recorder.Trouble as e:
                if line: line.destroy()
                begun(False); alert(None, "The screen cannot be recorded.", str(e)); return
            self.hold(); begun(True)
        if kind == "screen": place((0, 0, root().get_width(), root().get_height()))
        else: Chooser(place, window=kind == "window", movie=True)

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
        if "--record" in a:
            if recorder.stop_running(): return 0
            for s in (2, 15): GLib.unix_signal_add(0, s, lambda: self.act_stop() or not self.recording and self.quit() or True)      # finish the file when logging out
            if not kind: Panel(self, True).present(); return 0
            self.hold(); self.record(kind, delay, lambda ok: self.release()); return 0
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
            else: self.capture(kind, got, conf.get("grab", "pointer"))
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

    def tell(self, p, picture=True):
        try:
            Gio.bus_get_sync(Gio.BusType.SESSION, None).call_sync("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
                GLib.Variant("(susssasa{sv}i)", ("Grab", 0, "cheetah-grab", os.path.basename(p), "Saved in “%s”." % os.path.basename(os.path.dirname(p)), [], {"image-path": GLib.Variant("s", p)} if picture else {}, 4000)), None, 0, 1000, None)
        except GLib.Error: pass


def main(): run(Grab())


if __name__ == "__main__": main()
