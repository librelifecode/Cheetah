"""Camera: take pictures and short films with a webcam, with a few effects.

Every frame comes through an appsink into a cairo surface, so what is on screen is what is saved,
the pictures and the films alike."""
import datetime
import os
import re
import sys
import threading

import cairo
import gi
gi.require_version("Gst", "1.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import GdkPixbuf, Gio, Gst, PangoCairo  # noqa: E402

from ..config import conf  # noqa: E402
from ..ui import EDIT_PLAIN, HELP, WINDOW, App, Gdk, GLib, Gtk, Pango, Window, alert, button, hbox, label, popup, rounded, run, scrolled, spawn, vbox  # noqa: E402

# key: (name, the element that does it, what is done to the finished frame)
EFFECTS = {"none": ("Normal", "", ""),
           "mono": ("Black & White", "videobalance saturation=0.0 contrast=1.1", ""),
           "sepia": ("Sepia", "videobalance saturation=0.0", "sepia"),
           "vivid": ("Vivid", "videobalance saturation=1.8 contrast=1.15", ""),
           "aged": ("Aged Film", "agingtv", ""),
           "edges": ("Neon Edges", "edgetv", ""),
           "warp": ("Warp", "warptv", ""),
           "ripple": ("Ripple", "rippletv", ""),
           "dice": ("Dice", "dicetv", "")}
MODES = (("photo", "Picture"), ("four", "Four Pictures"), ("movie", "Movie"))
# (elements needed, ending, picture encoder, container, sound encoders)
FORMATS = (("vp8enc webmmux", ".webm", "vp8enc deadline=1 cpu-used=8 threads=4 target-bitrate=3000000", "webmmux", ("opusenc", "vorbisenc")),
           ("theoraenc oggmux", ".ogv", "theoraenc quality=48 speed-level=2", "oggmux", ("vorbisenc",)))
ENDINGS = (".jpg", ".jpeg", ".png", ".webm", ".ogv")


def have(name): return Gst.ElementFactory.find(name) is not None


def testing(): return os.environ.get("CHEETAH_CAMERA_TEST") == "1"


def effects():
    """Those whose elements are installed."""
    return [k for k, (_, element, _) in EFFECTS.items() if not element or have(element.split()[0])]


def movie_format(found=have):
    """(ending, picture encoder, container, sound encoder or None), or None if films cannot be made."""
    for need, end, video, mux, sounds in FORMATS:
        if all(found(n) for n in need.split()): return end, video, mux, next((s for s in sounds if found(s)), None)
    return None


def folder():
    chosen = conf.get("camera", "folder")
    if chosen: return os.path.expanduser(chosen)
    pictures = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_PICTURES)
    if not pictures or pictures.rstrip("/") == os.path.expanduser("~"): pictures = os.path.expanduser("~/Pictures")
    return os.path.join(pictures, "Camera")


def new_file(where, kind, end, when=None):
    """Make an empty file with a name nothing else has: "Photo 2026-12-23 at 14.05.10.jpg"."""
    os.makedirs(where, exist_ok=True)
    stem = "%s %s" % (kind, (when or datetime.datetime.now()).strftime("%Y-%m-%d at %H.%M.%S"))
    n = 1
    while True:
        path = os.path.join(where, stem + (" %d" % n if n > 1 else "") + end)
        try:
            os.close(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644))
            return path
        except FileExistsError: n += 1


def taken(where, limit=40):
    """The newest pictures and films in the folder, oldest first."""
    try: files = [e for e in os.scandir(where) if e.name.lower().endswith(ENDINGS) and not e.name.startswith(".") and e.is_file()]
    except OSError: return []
    return [e.path for e in sorted(files, key=lambda e: (e.stat().st_mtime, e.name))[-limit:]]


def tint(surface, what):
    if what != "sepia": return
    cr = cairo.Context(surface)
    cr.set_operator(cairo.OPERATOR_MULTIPLY); cr.set_source_rgb(1, .86, .63); cr.paint()
    cr.set_operator(cairo.OPERATOR_SCREEN); cr.set_source_rgb(.11, .07, .02); cr.paint()


def square_four(shots):
    """Four pictures of one size as two rows of two."""
    w, h, gap = shots[0].get_width(), shots[0].get_height(), 8
    out = cairo.ImageSurface(cairo.FORMAT_RGB24, 2 * w + 3 * gap, 2 * h + 3 * gap)
    cr = cairo.Context(out)
    cr.set_source_rgb(1, 1, 1); cr.paint()
    for i, s in enumerate(shots[:4]):
        cr.set_source_surface(s, gap + (i % 2) * (w + gap), gap + (i // 2) * (h + gap)); cr.paint()
    return out


def save_jpeg(surface, path):
    surface.flush()
    Gdk.pixbuf_get_from_surface(surface, 0, 0, surface.get_width(), surface.get_height()).savev(path, "jpeg", ["quality"], ["92"])


class Feed:
    """The running camera. tiles is a list of effect keys; frame(key, surface) is called on the main loop."""

    def __init__(self, device, keys, mirror, frame, failed, size=(1280, 720)):
        self.frame, self.failed, self.latest, self.queued, self.lock, self.alive = frame, failed, {}, False, threading.Lock(), True
        self.pipe = Gst.Pipeline.new(None)
        if device is None:
            source = Gst.ElementFactory.make("videotestsrc")
            source.set_property("is-live", True)
        else: source = device.create_element(None)
        if source is None: raise GLib.Error("the camera could not be opened")
        flip = "videoflip method=horizontal-flip ! " if mirror else ""
        limit = "width=640,height=480" if device is None else "width=(int)[2,%d],height=(int)[2,%d]" % size
        text = "videoconvert name=head ! videoscale ! video/x-raw,%s,pixel-aspect-ratio=1/1 ! videoconvert ! %stee name=t" % (limit, flip)
        for i, key in enumerate(keys):
            element = EFFECTS[key][1]
            text += " t. ! queue max-size-buffers=1 leaky=downstream ! "
            if len(keys) > 1: text += "videoscale ! video/x-raw,width=240,height=180,pixel-aspect-ratio=1/1 ! videorate drop-only=true max-rate=12 ! "
            if element: text += "videoconvert ! %s ! " % element
            text += "videoconvert ! video/x-raw,format=BGRx ! appsink name=s%d emit-signals=true max-buffers=1 drop=true sync=false" % i
        rest = Gst.parse_bin_from_description(text, False)
        rest.add_pad(Gst.GhostPad.new("sink", rest.get_by_name("head").get_static_pad("sink")))
        for i, key in enumerate(keys): rest.get_by_name("s%d" % i).connect("new-sample", self.sample, key)
        self.pipe.add(source); self.pipe.add(rest)
        if not source.link(rest): raise GLib.Error("the camera could not be connected")
        self.bus = self.pipe.get_bus(); self.bus.add_signal_watch()
        self.bus.connect("message::error", lambda b, m: self.alive and self.failed(m.parse_error()[0].message))
        if self.pipe.set_state(Gst.State.PLAYING) == Gst.StateChangeReturn.FAILURE:
            m = self.bus.pop_filtered(Gst.MessageType.ERROR)
            self.stop()
            raise GLib.Error(m.parse_error()[0].message if m else "the camera could not be started")

    def sample(self, sink, key):                 # on GStreamer's thread
        s = sink.emit("pull-sample")
        if not s: return Gst.FlowReturn.OK
        caps = s.get_caps().to_string()         # asking the structure differs between versions of python-gst
        w, h = (int(re.search(r"\b%s=\(int\)(\d+)" % k, caps).group(1)) for k in ("width", "height"))
        buf = s.get_buffer()
        data = bytearray(buf.extract_dup(0, buf.get_size()))
        if len(data) < w * h * 4: return Gst.FlowReturn.OK
        surface = cairo.ImageSurface.create_for_data(data, cairo.FORMAT_RGB24, w, h, w * 4)
        tint(surface, EFFECTS[key][2])
        with self.lock:
            self.latest[key] = surface
            if not self.queued: self.queued = True; GLib.idle_add(self.deliver)
        return Gst.FlowReturn.OK

    def deliver(self):
        with self.lock: got, self.latest, self.queued = self.latest, {}, False
        if self.alive:
            for key, surface in got.items(): self.frame(key, surface)
        return False

    def stop(self):
        self.alive = False
        self.bus.remove_signal_watch()
        self.pipe.set_state(Gst.State.NULL)


class Film:
    """Frames given to add() become a film; sound comes from the microphone if there is one."""

    def __init__(self, path, width, height, fmt, done, sound=True):
        self.path, self.done, self.size, self.ended, self.timer = path, done, (width, height), False, 0
        end, video, mux, encoder = fmt
        source = "audiotestsrc is-live=true volume=0.1" if testing() else "pulsesrc"
        audio = (" %s name=mic ! queue ! audioconvert ! audioresample ! %s ! queue ! mux." % (source, encoder)) if sound and encoder and have(source.split()[0]) else ""
        text = ("appsrc name=in is-live=true do-timestamp=true format=time ! queue ! videoconvert ! videoscale ! video/x-raw,format=I420,width=%d,height=%d ! %s ! queue ! mux. "
                "%s name=mux ! filesink name=out" % (width // 2 * 2, height // 2 * 2, video, mux)) + audio
        self.pipe = Gst.parse_launch(text)
        self.pipe.get_by_name("out").set_property("location", path)
        self.input = self.pipe.get_by_name("in")
        self.input.set_property("caps", Gst.Caps.from_string("video/x-raw,format=BGRx,width=%d,height=%d,framerate=0/1" % (width, height)))
        self.bus = self.pipe.get_bus(); self.bus.add_signal_watch(); self.bus.connect("message", self.message)
        self.sound = bool(audio)
        if self.pipe.set_state(Gst.State.PLAYING) == Gst.StateChangeReturn.FAILURE:
            self.close(); raise GLib.Error("the recording could not be started")

    def add(self, surface):
        if self.ended or (surface.get_width(), surface.get_height()) != self.size: return
        surface.flush()
        self.input.emit("push-buffer", Gst.Buffer.new_wrapped(bytes(surface.get_data())))

    def stop(self):
        if self.ended: return
        self.ended = True
        self.pipe.send_event(Gst.Event.new_eos())
        self.timer = GLib.timeout_add_seconds(8, lambda: self.finish("the film could not be finished") or False)

    def message(self, bus, m):
        if m.type == Gst.MessageType.EOS: self.finish(None)
        elif m.type == Gst.MessageType.ERROR: self.finish(m.parse_error()[0].message)

    def close(self):
        self.ended = True
        self.bus.remove_signal_watch()
        self.pipe.set_state(Gst.State.NULL)

    def finish(self, error):
        if self.timer: GLib.source_remove(self.timer); self.timer = 0
        if not self.done: return
        done, self.done = self.done, None
        self.close()
        done(self.path, error)


class Booth(Window):
    def __init__(self, app):
        self.states = app.states                  # before the actions are made
        super().__init__(app, "Camera", 700, 640)
        self.feed, self.film, self.surface, self.tiles, self.devices = None, None, None, {}, []
        self.count, self.timers, self.shots, self.began, self.viewing, self.thumbs, self.alive, self.minimised = 0, set(), [], 0, None, {}, True, False

        self.view = Gtk.DrawingArea(); self.view.set_size_request(480, 340)
        self.view.connect("draw", self.draw_view)
        self.message = label("", "title-2", x=.5, wrap=True, justify=Gtk.Justification.CENTER, max_width_chars=44)
        self.detail = label("", "aqua-small", x=.5, wrap=True, justify=Gtk.Justification.CENTER, max_width_chars=50)
        trouble = vbox(self.message, self.detail, hbox(None, button("Try Again", self.act_try_again, True), None), spacing=12, margin=30, valign=Gtk.Align.CENTER)

        self.effect_keys = effects()
        grid = Gtk.Grid(column_homogeneous=True, row_homogeneous=True, column_spacing=6, row_spacing=6, margin=8)
        self.areas = {}
        for i, key in enumerate(self.effect_keys):
            a = Gtk.DrawingArea(hexpand=True, vexpand=True); a.set_size_request(150, 110)
            a.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
            a.connect("draw", self.draw_tile, key)
            a.connect("button-press-event", lambda w, e, k=key: self.choose_effect(k))
            self.areas[key] = a
            grid.attach(a, i % 3, i // 3, 1, 1)

        self.pages = Gtk.Stack()
        for name, w in (("view", self.view), ("effects", grid), ("trouble", trouble)): self.pages.add_named(w, name)

        self.modes = {}
        modes = hbox(spacing=0)
        modes.get_style_context().add_class("linked")
        first = None
        for key, name in MODES:
            b = Gtk.RadioButton.new_with_label_from_widget(first, name)
            first = first or b
            b.set_mode(False); b.set_can_focus(False)
            b.connect("toggled", lambda w, k=key: w.get_active() and self.lookup_action("mode").activate(GLib.Variant("s", k)))
            modes.pack_start(b, False, False, 0)
            self.modes[key] = b
        modes.set_valign(Gtk.Align.CENTER)
        self.shutter = Gtk.Button(relief=Gtk.ReliefStyle.NONE, can_focus=False, tooltip_text="Take (Space)")
        face = Gtk.DrawingArea(); face.set_size_request(54, 54); face.connect("draw", self.draw_shutter)
        self.shutter.add(face)
        self.shutter.connect("clicked", lambda *a: self.act_shoot())
        self.effects_button = button("Effects", self.act_effects)
        self.effects_button.set_valign(Gtk.Align.CENTER); self.effects_button.set_can_focus(False)
        controls = Gtk.Box(margin=6, margin_start=12, margin_end=12)
        controls.pack_start(modes, False, False, 0)
        controls.set_center_widget(self.shutter)
        controls.pack_end(self.effects_button, False, False, 0)

        self.strip = Gtk.Box(spacing=6, margin=6)
        self.roll = scrolled(self.strip, v=Gtk.PolicyType.NEVER)
        self.roll.set_size_request(-1, 90)
        for w, grow in ((self.pages, True), (controls, False), (Gtk.Separator(), False), (self.roll, False)): self.box.pack_start(w, grow, grow, 0)

        self.white = Gtk.DrawingArea(no_show_all=True)
        self.white.connect("draw", lambda w, cr: (cr.set_source_rgb(1, 1, 1), cr.paint()))
        self.overlay.add_overlay(self.white)

        self.monitor = None
        self.connect("key-press-event", self.key)
        self.connect("window-state-event", self.state_changed)
        self.connect("destroy", self.gone)
        self.show_all()
        self.fill_strip()
        GLib.idle_add(self.find_devices)

    # --- devices
    def find_devices(self):
        if not self.alive: return False
        if not testing():
            self.monitor = Gst.DeviceMonitor.new()
            self.monitor.add_filter("Video/Source", None)
            bus = self.monitor.get_bus(); bus.add_signal_watch()
            bus.connect("message", self.device_message)
            self.monitor.start()
        self.listed()
        self.start()
        return False

    def listed(self):
        self.devices = list(self.monitor.get_devices() or []) if self.monitor else []
        menu = self.app.camera_menu
        menu.remove_all()
        for name in ["Test Picture"] if testing() else [d.get_display_name() for d in self.devices]:
            item = Gio.MenuItem.new(name, None)
            item.set_action_and_target_value("win.device", GLib.Variant("s", name))
            menu.append_item(item)
        d = self.device()
        self.lookup_action("device").set_state(GLib.Variant("s", "Test Picture" if testing() else d.get_display_name() if d else ""))

    def device(self):
        want = conf.get("camera", "device")
        return next((d for d in self.devices if d.get_display_name() == want), self.devices[0] if self.devices else None)

    def device_message(self, bus, m):
        if m.type not in (Gst.MessageType.DEVICE_ADDED, Gst.MessageType.DEVICE_REMOVED): return
        before = self.current_name
        self.listed()
        d = self.device()
        if self.minimised: return
        if not self.feed or (d and d.get_display_name()) != before: self.start()

    current_name = None

    # --- the camera
    def start(self):
        self.release()
        if not self.alive or self.minimised or self.viewing: return
        d = self.device()
        if not testing() and not d:
            self.trouble("No camera was found", "Connect a webcam, then press Try Again.")
            return
        picking = self.pages.get_visible_child_name() == "effects"
        chosen = conf.get("camera", "effect")
        keys = self.effect_keys if picking else [chosen if chosen in self.effect_keys else "none"]
        self.current_name = d.get_display_name() if d else None
        try: self.feed = Feed(None if testing() else d, keys, conf.get("camera", "mirror"), self.arrived, self.failed)
        except GLib.Error as e: self.failed(e.message); return
        if not picking: self.pages.set_visible_child_name("view")
        self.sensitive()

    def release(self):
        """Let go of the camera, ending anything that was being taken."""
        self.cancel()
        if self.feed: self.feed.stop(); self.feed = None
        self.surface = None

    def failed(self, why):
        self.release()
        self.trouble("The camera could not be used", why + "\nAnother program may have it.")

    def trouble(self, what, detail):
        self.message.set_text(what); self.detail.set_text(detail)
        self.pages.set_visible_child_name("trouble")
        self.sensitive()

    def sensitive(self):
        on = bool(self.feed) and self.pages.get_visible_child_name() == "view"
        self.shutter.set_sensitive(on or bool(self.viewing))
        self.effects_button.set_sensitive(bool(self.feed) and not self.busy())
        self.effects_button.set_label("Back" if self.pages.get_visible_child_name() == "effects" else "Effects")
        for b in self.modes.values(): b.set_sensitive(not self.busy())
        self.modes[self.states["mode"]].set_active(True)
        self.shutter.queue_draw()

    def arrived(self, key, surface):
        if self.pages.get_visible_child_name() == "effects":
            self.tiles[key] = surface
            if key in self.areas: self.areas[key].queue_draw()
            return
        first = self.surface is None
        self.surface = surface
        if self.film: self.film.add(surface)
        if not self.viewing: self.view.queue_draw()
        if first: self.sensitive()

    def state_changed(self, w, e):
        minimised = bool(e.new_window_state & Gdk.WindowState.ICONIFIED)
        if minimised != self.minimised:
            self.minimised = minimised
            if minimised: self.release()
            else: self.start()
        return False

    def on_close(self):
        if self.film:
            self.closing = True
            self.stop_film()
            return True
        return False

    closing = False

    def gone(self, *a):
        self.alive = False
        self.release()
        if self.monitor: self.monitor.stop()

    # --- drawing
    def paint_fit(self, cr, surface, width, height, fill=False):
        sw, sh = surface.get_width(), surface.get_height()
        k = (max if fill else min)(width / sw, height / sh)
        cr.save()
        cr.translate((width - sw * k) / 2, (height - sh * k) / 2); cr.scale(k, k)
        cr.set_source_surface(surface); cr.paint()
        cr.restore()

    def text(self, cr, widget, t, x, y, font, rgb=(1, 1, 1)):
        l = widget.create_pango_layout(t)
        l.set_font_description(Pango.FontDescription(font))
        w, h = l.get_pixel_size()
        cr.move_to(x - w / 2 + 1, y - h / 2 + 2); cr.set_source_rgba(0, 0, 0, .6); PangoCairo.show_layout(cr, l)
        cr.move_to(x - w / 2, y - h / 2); cr.set_source_rgb(*rgb); PangoCairo.show_layout(cr, l)

    def draw_view(self, w, cr):
        width, height = w.get_allocated_width(), w.get_allocated_height()
        cr.set_source_rgb(.06, .06, .07); cr.paint()
        if self.viewing:
            if isinstance(self.viewing, cairo.ImageSurface): self.paint_fit(cr, self.viewing, width, height)
            return
        if not self.surface:
            self.text(cr, w, "Starting the camera…", width / 2, height / 2, "Sans 13")
            return
        self.paint_fit(cr, self.surface, width, height)
        if self.count: self.text(cr, w, str(self.count), width / 2, height / 2, "Sans Bold 110")
        if self.shots: self.text(cr, w, "%d of 4" % len(self.shots), width / 2, 22, "Sans Bold 14")
        if self.film:
            s = int((GLib.get_monotonic_time() - self.began) / 1e6)
            rounded(cr, width / 2 - 46, 10, 92, 26, 13); cr.set_source_rgba(0, 0, 0, .6); cr.fill()
            cr.arc(width / 2 - 28, 23, 6, 0, 6.3); cr.set_source_rgb(.95, .15, .1); cr.fill()
            self.text(cr, w, "%d:%02d" % divmod(s, 60), width / 2 + 8, 23, "Sans Bold 11")

    def draw_tile(self, w, cr, key):
        width, height = w.get_allocated_width(), w.get_allocated_height()
        rounded(cr, 1, 1, width - 2, height - 2, 7)
        cr.save(); cr.clip()
        cr.set_source_rgb(.12, .12, .13); cr.paint()
        if key in self.tiles: self.paint_fit(cr, self.tiles[key], width, height, True)
        self.text(cr, w, EFFECTS[key][0], width / 2, height - 14, "Sans Bold 10")
        cr.restore()
        if key == conf.get("camera", "effect"):
            rounded(cr, 2, 2, width - 4, height - 4, 7); cr.set_source_rgb(.2, .55, 1); cr.set_line_width(4); cr.stroke()

    def draw_shutter(self, w, cr):
        x, y = w.get_allocated_width() / 2, w.get_allocated_height() / 2
        on = self.shutter.get_sensitive()
        cr.arc(x, y, 25, 0, 6.3)
        g = cairo.LinearGradient(0, y - 25, 0, y + 25)
        g.add_color_stop_rgb(0, .98, .98, .99); g.add_color_stop_rgb(1, .66, .68, .72)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.38, .39, .43); cr.set_line_width(1); cr.stroke()
        cr.arc(x, y, 19, 0, 6.3)
        g = cairo.LinearGradient(0, y - 19, 0, y + 19)
        g.add_color_stop_rgb(0, *((1, .5, .45) if on else (.75, .75, .77))); g.add_color_stop_rgb(1, *((.78, .04, .03) if on else (.58, .58, .6)))
        cr.set_source(g); cr.fill()
        cr.save(); cr.translate(x, y - 10); cr.scale(12, 6); cr.arc(0, 0, 1, 0, 6.3); cr.restore(); cr.set_source_rgba(1, 1, 1, .4); cr.fill()
        cr.set_source_rgb(1, 1, 1)
        if self.film or self.busy(): rounded(cr, x - 7, y - 7, 14, 14, 2); cr.fill()
        elif self.states["mode"] == "movie": cr.arc(x, y, 6, 0, 6.3); cr.fill()

    # --- taking
    def busy(self): return bool(self.timers or self.film)

    def after(self, ms, fn):
        def go():
            self.timers.discard(tag)
            fn()
            return False
        tag = GLib.timeout_add(ms, go)
        self.timers.add(tag)

    def cancel(self):
        for t in self.timers: GLib.source_remove(t)
        self.timers.clear()
        self.count, self.shots = 0, []
        self.white.hide()
        if self.film: self.stop_film()

    def act_shoot(self):
        if self.viewing: self.back(); return
        if self.film: self.stop_film(); return
        if self.timers: self.cancel(); self.sensitive(); return
        if not self.feed or self.surface is None or self.pages.get_visible_child_name() != "view": return
        take = self.record if self.states["mode"] == "movie" else self.snap
        if conf.get("camera", "countdown"): self.countdown(3, take)
        else: take()
        self.sensitive()

    def countdown(self, n, then):
        self.count = n
        self.view.queue_draw()
        if n: self.after(1000, lambda: self.countdown(n - 1, then))
        else: then(); self.sensitive()

    def flash(self):
        if not conf.get("camera", "flash"): return
        self.white.show()
        GLib.timeout_add(180, lambda: self.alive and self.white.hide())

    def snap(self):
        s = self.surface
        if s is None: return
        self.flash()
        copy = cairo.ImageSurface(cairo.FORMAT_RGB24, s.get_width(), s.get_height())
        cr = cairo.Context(copy); cr.set_source_surface(s); cr.paint()
        if self.states["mode"] == "four":
            self.shots.append(copy)
            if len(self.shots) < 4:
                self.after(1200, self.snap)
                return
            copy, self.shots = square_four(self.shots), []
        try:
            path = new_file(folder(), "Photo", ".jpg")
            save_jpeg(copy, path)
        except (OSError, GLib.Error) as e: self.say("The picture could not be saved.", str(e)); return
        self.fill_strip()
        self.sensitive()

    def record(self):
        fmt = movie_format()
        if not fmt: self.say("Movies cannot be made.", "They need the package gstreamer1.0-plugins-good."); return
        try:
            path = new_file(folder(), "Clip", fmt[0])
            w, h = self.surface.get_width(), self.surface.get_height()
            try: self.film = Film(path, w, h, fmt, self.filmed)
            except GLib.Error: self.film = Film(path, w, h, fmt, self.filmed, sound=False)
        except (OSError, GLib.Error) as e: self.say("The movie could not be started.", str(e)); return
        self.began = GLib.get_monotonic_time()

    def stop_film(self):
        if self.film: self.film.stop()

    def filmed(self, path, error):
        film, self.film = self.film, None
        if error:
            try:
                if not os.path.getsize(path) or "finished" in error: os.remove(path)
            except OSError: pass
            if film and film.sound and self.alive and not self.closing: self.say("The movie could not be recorded.", error)
        if self.closing: self.destroy(); return
        if self.alive:
            self.fill_strip()
            self.sensitive()

    def say(self, what, detail):
        alert(self, what, detail)

    # --- the pictures taken
    def fill_strip(self):
        for c in self.strip.get_children(): c.destroy()
        files = taken(folder())
        for path in files:
            b = Gtk.Button(relief=Gtk.ReliefStyle.NONE, can_focus=False, tooltip_text=os.path.basename(path))
            b.add(self.thumb(path))
            b.connect("clicked", lambda w, p=path: self.look(p))
            b.connect("button-press-event", self.strip_menu, path)
            self.strip.pack_start(b, False, False, 0)
        if not files: self.strip.pack_start(label("The pictures you take appear here.", "aqua-small", "dim-label", x=.5), True, True, 0)
        self.strip.show_all()
        adj = self.roll.get_hadjustment()
        GLib.idle_add(lambda: adj.set_value(adj.get_upper()))

    def thumb(self, path):
        if path.lower().endswith((".webm", ".ogv")): return Gtk.Image(icon_name="video-x-generic", pixel_size=64)
        image = self.thumbs.get(path)
        if image is None:
            try: image = self.thumbs[path] = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, 110, 70, True)
            except GLib.Error: return Gtk.Image(icon_name="image-x-generic", pixel_size=64)
        return Gtk.Image.new_from_pixbuf(image)

    def look(self, path):
        if self.busy(): return
        if path.lower().endswith((".webm", ".ogv")):
            try: Gio.AppInfo.launch_default_for_uri(Gio.File.new_for_path(path).get_uri(), None)
            except GLib.Error as e: self.say("The movie could not be opened.", e.message)
            return
        try:
            pix = GdkPixbuf.Pixbuf.new_from_file(path)
        except GLib.Error as e: self.say("The picture could not be opened.", e.message); return
        self.release()
        s = cairo.ImageSurface(cairo.FORMAT_RGB24, pix.get_width(), pix.get_height())
        cr = cairo.Context(s); Gdk.cairo_set_source_pixbuf(cr, pix, 0, 0); cr.paint()
        self.viewing = s
        self.pages.set_visible_child_name("view")
        self.set_title(os.path.basename(path))
        self.effects_button.set_label("Camera")
        self.effects_button.set_sensitive(True)
        self.shutter.set_sensitive(True)
        self.view.queue_draw()

    def back(self):
        self.viewing = None
        self.set_title("Camera")
        self.start()
        self.sensitive()

    def strip_menu(self, w, e, path):
        if e.button != 3: return False
        self.chosen = path
        movie = path.lower().endswith((".webm", ".ogv"))
        spec = [("Open" if movie else "Open in Preview", "win.open-taken"), ("Show in Finder", "win.reveal")]
        if not movie: spec.append(("Add to Photos", "win.add-to-photos"))
        popup(w, spec + [None, ("Move to Trash", "win.trash")], e)
        return True

    chosen = None

    def act_open_taken(self):
        if not self.chosen: return
        if self.chosen.lower().endswith((".webm", ".ogv")): self.look(self.chosen)
        else: spawn("cheetah-preview", self.chosen)

    def act_reveal(self):
        if self.chosen: spawn("cheetah-finder", "--reveal", self.chosen)

    def act_add_to_photos(self):
        if self.chosen: spawn("cheetah-photos", self.chosen)

    def act_trash(self):
        if not self.chosen: return
        try: Gio.File.new_for_path(self.chosen).trash(None)
        except GLib.Error as e: self.say("It could not be moved to the Trash.", e.message); return
        self.thumbs.pop(self.chosen, None)
        self.chosen = None
        if self.viewing: self.back()
        self.fill_strip()

    # --- menus and keys
    def key(self, w, e):
        if e.keyval == Gdk.KEY_space: self.act_shoot(); return True
        if e.keyval == Gdk.KEY_Escape:
            if self.viewing: self.back()
            elif self.pages.get_visible_child_name() == "effects": self.act_effects()
            elif self.timers: self.cancel(); self.sensitive()
            elif self.film: self.stop_film()
            else: return False
            return True
        return False

    def act_effects(self):
        if self.viewing: self.back(); return
        if self.busy() or not self.feed: return
        self.pages.set_visible_child_name("view" if self.pages.get_visible_child_name() == "effects" else "effects")
        self.tiles = {}
        self.start()

    def choose_effect(self, key):
        conf.set("camera", "effect", key)
        self.pages.set_visible_child_name("view")
        self.start()

    def act_try_again(self):
        self.pages.set_visible_child_name("view")
        self.listed()
        self.start()

    def act_mode(self, value):
        self.states["mode"] = value
        if value in self.modes: self.modes[value].set_active(True)
        self.shutter.queue_draw()

    def act_device(self, value):
        conf.set("camera", "device", value)
        self.start()

    def act_mirror(self, on):
        conf.set("camera", "mirror", on)
        if self.feed: self.start()

    def act_countdown(self, on): conf.set("camera", "countdown", on)
    def act_flash(self, on): conf.set("camera", "flash", on)

    def act_show_folder(self):
        os.makedirs(folder(), exist_ok=True)
        spawn("cheetah-finder", folder())


class Camera(App):
    ident, name, icon, blurb = "org.cheetah.Camera", "Camera", "cheetah-camera", "Pictures and films from your webcam."
    help_topic = "apps"

    def __init__(self):
        Gst.init(None)
        self.states = dict(mode="photo", device="", mirror=bool(conf.get("camera", "mirror")), countdown=bool(conf.get("camera", "countdown")), flash=bool(conf.get("camera", "flash")))
        self.camera_menu = Gio.Menu()
        super().__init__()

    def menus(self):
        return [("File", [("Take", "win.shoot"), ("Show Pictures Folder", "win.show-folder"), None, ("Close", "win.close", "<Primary>w")]),
                EDIT_PLAIN,
                ("View", [("Picture", "win.mode::photo", "<Primary>1"), ("Four Pictures", "win.mode::four", "<Primary>2"), ("Movie", "win.mode::movie", "<Primary>3"), None,
                          ("Effects", "win.effects", "<Primary>e"), ("Mirror Picture", "win.mirror"), ("Countdown", "win.countdown"), ("Flash", "win.flash")]),
                ("Device", self.camera_menu),
                WINDOW, HELP]

    def do_activate(self): (self.get_windows() or [Booth(self)])[0].present()


def main():
    Gst.init(sys.argv)
    run(Camera())


if __name__ == "__main__": main()
