"""Player: music and movies.

cheetah-player [FILE|FOLDER|URL …]"""
import math
import os
import random
import re

import cairo
import gi

gi.require_version("Gst", "1.0"); gi.require_version("GstVideo", "1.0")
from gi.repository import Gst, GstVideo

from .. import x11
from ..config import conf
from ..docapp import DocApp, takes_files
from ..ui import HELP, WINDOW, App, Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, Window, accent_rgb, alert, ask_text, build_menu, button, file_dialog, hbox, label, rounded, run, scrolled, themed_icon, vbox

AUDIO = (".mp3", ".ogg", ".oga", ".opus", ".flac", ".wav", ".m4a", ".aac", ".wma", ".aif", ".aiff", ".ape", ".mpc", ".wv", ".mid", ".mka", ".ac3")
VIDEO = (".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".mpg", ".mpeg", ".ogv", ".wmv", ".flv", ".3gp", ".ts", ".m2ts", ".vob")
LISTS = (".m3u", ".m3u8", ".pls")
BANDS = 24
COLS = NOW, TITLE, ARTIST, TIME, URI = range(5)


def clock(ns):
    s = max(0, int(ns // Gst.SECOND)); h, s = divmod(s, 3600)
    return "%d:%02d:%02d" % (h, *divmod(s, 60)) if h else "%d:%02d" % divmod(s, 60)


def expand(paths):
    """Folders and playlists become the tracks in them."""
    from ..finder.model import natural
    out = []
    for p in paths:
        if "://" in p: out.append(p)
        elif os.path.isdir(p):
            for d, dirs, files in os.walk(p):
                dirs.sort(key=natural)
                out += [os.path.join(d, f) for f in sorted(files, key=natural) if f.lower().endswith(AUDIO + VIDEO)]
        elif p.lower().endswith(LISTS): out += read_list(p)
        elif os.path.exists(p): out.append(p)
    return out


def read_list(path):
    out = []
    try:
        with open(path, encoding="utf-8", errors="replace") as f: lines = [l.strip() for l in f]
    except OSError: return out
    for l in lines:
        if path.lower().endswith(".pls"):
            if not l.lower().startswith("file"): continue
            l = l.partition("=")[2].strip()
        if not l or l.startswith("#"): continue
        if l.startswith("file://"): l = Gio.File.new_for_uri(l).get_path() or ""
        if "://" in l: out.append(l)
        elif l:
            l = os.path.join(os.path.dirname(path), l)
            if os.path.exists(l): out.append(l)
    return out


class Lcd(Gtk.DrawingArea):
    """The display strip: title, artist, elapsed time and a track to drag along."""

    def __init__(self, win):
        super().__init__(hexpand=True)
        self.win, self.drag, self.scroll = win, None, 0
        self.set_size_request(200, 48)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK | Gdk.EventMask.BUTTON1_MOTION_MASK)
        self.connect("draw", self.draw); self.connect("button-press-event", self.press); self.connect("motion-notify-event", self.motion); self.connect("button-release-event", self.release)

    def span(self): W = self.get_allocated_width(); return 58, W - 58

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height()
        rounded(cr, .5, .5, W - 1, H - 1, 6)
        g = cairo.LinearGradient(0, 0, 0, H)
        for o, c in ((0, (.80, .83, .72)), (.12, (.92, .94, .85)), (.5, (.90, .92, .82)), (.51, (.86, .89, .77)), (1, (.95, .96, .90))): g.add_color_stop_rgb(o, *c)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.45, .47, .42); cr.set_line_width(1); cr.stroke()
        p = self.win
        lay = self.create_pango_layout(""); lay.set_width((W - 24) * Pango.SCALE); lay.set_alignment(Pango.Alignment.CENTER); lay.set_ellipsize(Pango.EllipsizeMode.MIDDLE)

        def text(t, y, size, bold=False):
            f = self.create_pango_context().get_font_description().copy(); f.set_absolute_size(size * Pango.SCALE); f.set_weight(Pango.Weight.BOLD if bold else Pango.Weight.NORMAL); lay.set_font_description(f)
            lay.set_text(t, -1); cr.move_to(12, y); cr.set_source_rgb(.12, .14, .10)
            from gi.repository import PangoCairo
            PangoCairo.show_layout(cr, lay)
        text(p.title_text(), 3, 12, True); text(p.sub_text(), 18, 10)
        if p.length <= 0: return
        a, b = self.span(); y = H - 11
        pos = self.drag if self.drag is not None else p.position() / p.length
        pos = min(1, max(0, pos))
        cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(9)
        t = clock(pos * p.length); e = cr.text_extents(t); cr.move_to(a - 7 - e.x_advance, y + 3); cr.show_text(t)
        cr.move_to(b + 7, y + 3); cr.show_text("-" + clock(p.length * (1 - pos)))
        cr.set_source_rgb(.30, .32, .27); cr.rectangle(a + .5, y - 3.5, b - a - 1, 7); cr.stroke()
        cr.set_source_rgba(.30, .32, .27, .55); cr.rectangle(a + 1, y - 3, (b - a - 2) * pos, 6); cr.fill()
        x = a + (b - a) * pos                                         # a small diamond marks the place
        cr.move_to(x, y - 6); cr.line_to(x + 6, y); cr.line_to(x, y + 6); cr.line_to(x - 6, y); cr.close_path(); cr.set_source_rgb(.14, .16, .12); cr.fill()

    def at(self, x): a, b = self.span(); return min(1, max(0, (x - a) / max(1, b - a)))

    def press(self, w, e):
        a, b = self.span()
        if e.button == 1 and self.win.length > 0 and self.win.can_seek and a - 6 <= e.x <= b + 6 and e.y > self.get_allocated_height() - 22: self.drag = self.at(e.x); self.queue_draw()
        return True

    def motion(self, w, e):
        if self.drag is not None: self.drag = self.at(e.x); self.queue_draw()

    def release(self, w, e):
        if self.drag is not None: self.win.seek(self.drag * self.win.length); self.drag = None; self.queue_draw()


class Screen(Gtk.DrawingArea):
    """Where movies play; for music, the cover and dancing bars."""

    def __init__(self, win):
        super().__init__(hexpand=True, vexpand=True)
        self.win, self.levels, self.cover, self.xid, self.shown = win, [0.0] * BANDS, None, 0, None
        self.set_size_request(320, 150)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.SCROLL_MASK)
        self.connect("realize", self.made); self.connect("draw", self.draw); self.connect("size-allocate", lambda *a: GLib.timeout_add(40, self.fresh))

    def fresh(self):
        """The sink only looks at the window's size when told to."""
        if self.win.video and self.win.sink and self.xid:
            GstVideo.VideoOverlay.expose(self.win.sink)
            size = self.get_allocated_width(), self.get_allocated_height()
            if self.win.want == "paused" and size != self.shown: self.win.seek(self.win.position())      # draw the still picture again at the new size
            self.shown = size
        return False

    def made(self, w):
        g = self.get_window(); g.ensure_native(); self.xid = g.get_xid(); Gdk.Display.get_default().sync()
        x11.set_background(self.xid, 0)

    def draw(self, w, cr):
        p = self.win
        if p.video and p.sink:
            GstVideo.VideoOverlay.expose(p.sink); return True
        W, H = w.get_allocated_width(), w.get_allocated_height()
        g = cairo.LinearGradient(0, 0, 0, H); g.add_color_stop_rgb(0, .04, .05, .09); g.add_color_stop_rgb(1, .13, .17, .27); cr.set_source(g); cr.paint()
        x0 = 0
        if self.cover:
            s = min(H - 28, W * .4); c = self.cover; k = s / max(c.get_width(), c.get_height())
            cr.save(); cr.translate(16, (H - c.get_height() * k) / 2); cr.scale(k, k); Gdk.cairo_set_source_pixbuf(cr, c, 0, 0); cr.paint(); cr.restore()
            x0 = 16 + c.get_width() * k
        bw = (W - x0 - 32) / BANDS; base = H * .78
        c = accent_rgb()
        for n, v in enumerate(self.levels):
            h = v * (base - 14); x = x0 + 16 + n * bw
            g = cairo.LinearGradient(0, base - h, 0, base); g.add_color_stop_rgb(0, *(min(1, k + .5) for k in c)); g.add_color_stop_rgb(1, *c)
            cr.set_source(g); cr.rectangle(x + 1, base - max(2, h), bw - 3, max(2, h)); cr.fill()
            g = cairo.LinearGradient(0, base, 0, base + h * .4 + 1); g.add_color_stop_rgba(0, *c, .4); g.add_color_stop_rgba(1, *c, 0)       # reflection
            cr.set_source(g); cr.rectangle(x + 1, base + 2, bw - 3, h * .4); cr.fill()
        return True


class PlayerWindow(Window):
    states = {"shuffle": conf.get("player", "shuffle", False), "repeat": conf.get("player", "repeat", "none"), "mute": False, "speed": "1.0"}

    def __init__(self, app):
        super().__init__(app, "Player", 460, 420)
        self.uri, self.tags, self.length, self.video, self.sink, self.want, self.size, self.can_seek = None, {}, 0, False, None, "stopped", None, True
        self.shuffle, self.repeat, self.speed, self.order, self.full, self.quiet, self.failed, self.inhibit = conf.get("player", "shuffle", False), conf.get("player", "repeat", "none"), 1.0, [], False, 0, 0, 0
        self.screen, self.lcd = Screen(self), Lcd(self)
        self.b_prev = self.gel("media-skip-backward", 32, "Previous", self.act_previous); self.b_play = self.gel("media-playback-start", 44, "Play", self.act_play); self.b_next = self.gel("media-skip-forward", 32, "Next", self.act_next)
        self.vol = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 1, .05); self.vol.set_draw_value(False); self.vol.set_size_request(84, -1); self.vol.set_can_focus(False)
        self.vol.set_value(float(conf.get("player", "volume", 0.8))); self.vol.connect("value-changed", self.volumed)
        self.controls = hbox(self.b_prev, self.b_play, self.b_next, themed_icon("audio-volume-medium-symbolic", 16), self.vol, (self.lcd,), spacing=6, margin=10)
        self.store = Gtk.ListStore(str, str, str, str, str)
        self.tree = Gtk.TreeView(model=self.store, reorderable=True, enable_search=False)
        self.tree.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE)
        for t, c, w in (("", NOW, 24), ("Title", TITLE, 220), ("Artist", ARTIST, 120), ("Time", TIME, 56)):
            r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END, xalign=1 if c == TIME else 0); col = Gtk.TreeViewColumn(t, r, text=c); col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); col.set_fixed_width(w); col.set_resizable(c != NOW); col.set_expand(c == TITLE); self.tree.append_column(col)
        self.tree.connect("row-activated", lambda t, p, c: self.play_row(p)); self.tree.connect("button-press-event", self.listmenu)
        self.list = scrolled(self.tree, corner=True); self.list.set_size_request(-1, 130)
        self.box.pack_start(self.screen, True, True, 0); self.box.pack_start(self.controls, False, False, 0); self.box.pack_start(self.list, True, True, 0)
        takes_files(self.box, lambda p: self.append(p, play=not self.uri))
        self.connect("key-press-event", self.key); self.connect("destroy", self.gone); self.connect("window-state-event", self.stated)
        self.screen.connect("button-press-event", self.clicked); self.screen.connect("motion-notify-event", lambda *a: self.wake()); self.screen.connect("scroll-event", self.wheel)
        self.engine()
        self.timer = GLib.timeout_add(250, self.tick)
        self.show_all(); self.update()

    def gel(self, icon, size, tip, fn):
        b = Gtk.Button(relief=Gtk.ReliefStyle.NONE, can_focus=False, tooltip_text=tip, valign=Gtk.Align.CENTER); b.get_style_context().add_class("big-tool")
        b.im = themed_icon(icon, size); b.add(b.im); b.connect("clicked", lambda *a: fn()); return b

    # --- the pipeline
    def engine(self):
        make = Gst.ElementFactory.make
        self.pipe = make("playbin", None)
        self.pipe.set_property("video-sink", self.video_sink())
        name = os.environ.get("CHEETAH_AUDIO_SINK")
        if name: a = make(name, None); a.set_property("sync", True); self.pipe.set_property("audio-sink", a)
        spec, tempo = make("spectrum", None), make("scaletempo", None)
        chain = [e for e in (tempo, spec) if e]
        if spec: spec.set_property("bands", 128); spec.set_property("interval", 60 * Gst.MSECOND); spec.set_property("threshold", -70)
        if chain:
            b = Gst.Bin.new(None)
            for e in chain: b.add(e)
            for x, y in zip(chain, chain[1:]): x.link(y)
            b.add_pad(Gst.GhostPad.new("sink", chain[0].get_static_pad("sink"))); b.add_pad(Gst.GhostPad.new("src", chain[-1].get_static_pad("src")))
            self.pipe.set_property("audio-filter", b)
        self.pipe.set_property("volume", self.vol.get_value() ** 3)
        bus = self.pipe.get_bus(); bus.add_signal_watch(); bus.enable_sync_message_emission()
        bus.connect("sync-message::element", self.sync); bus.connect("message", self.message)

    @staticmethod
    def video_sink():
        """The first sink that really works here; Xv is missing in most virtual machines."""
        for n in (os.environ.get("CHEETAH_VIDEO_SINK"), "xvimagesink", "ximagesink"):
            s = n and Gst.ElementFactory.make(n, None)
            if not s: continue
            ok = s.set_state(Gst.State.READY) != Gst.StateChangeReturn.FAILURE; s.set_state(Gst.State.NULL)
            if ok:
                if s.find_property("handle-events"): s.set_property("handle-events", False)
                return s
        return Gst.ElementFactory.make("fakesink", None)

    def sync(self, bus, m):
        if GstVideo.is_video_overlay_prepare_window_handle_message(m): self.sink = m.src; m.src.set_window_handle(self.screen.xid)

    def message(self, bus, m):
        t = m.type
        if t == Gst.MessageType.EOS: self.ended()
        elif t == Gst.MessageType.ERROR:
            e, dbg = m.parse_error(); self.pipe.set_state(Gst.State.NULL); self.trouble(e)
        elif t == Gst.MessageType.TAG:
            l = m.parse_tag()
            for k in ("title", "artist", "album"):
                ok, v = l.get_string(k)
                if ok and v: self.tags[k] = v
            for k in ("image", "preview-image"):
                ok, s = l.get_sample(k)
                if ok and not self.screen.cover: self.set_cover(s)
            self.retitle()
        elif t in (Gst.MessageType.ASYNC_DONE, Gst.MessageType.DURATION_CHANGED): self.measure()
        elif t == Gst.MessageType.STATE_CHANGED and m.src == self.pipe: self.update()
        elif t == Gst.MessageType.BUFFERING:
            n = m.parse_buffering()
            if self.want == "playing": self.pipe.set_state(Gst.State.PAUSED if n < 100 else Gst.State.PLAYING)
        elif t == Gst.MessageType.CLOCK_LOST: self.pipe.set_state(Gst.State.PAUSED); self.pipe.set_state(Gst.State.PLAYING)
        elif t == Gst.MessageType.ELEMENT and m.get_structure() and m.get_structure().get_name() == "spectrum": self.bars(m.get_structure())

    def bars(self, st):
        if self.video: return
        v = self.parse_levels(st.to_string())
        if not v: return
        out = []
        for n in range(BANDS):                                       # wider bands towards the treble, as ears hear
            a = int(len(v) * (2 ** (n / BANDS * 6) - 1) / 63); b = max(a + 1, int(len(v) * (2 ** ((n + 1) / BANDS * 6) - 1) / 63))
            out.append(min(1, max(0, (max(v[a:b]) + 70) / 60)))
        self.screen.levels = [max(o, p - .07) for o, p in zip(out, self.screen.levels)]
        self.screen.queue_draw()

    @staticmethod
    def parse_levels(s):
        i = s.find("magnitude=")
        if i < 0: return []
        a, b = s.find("{", i), s.find("}", i)
        if a < 0: a, b = s.find("<", i), s.find(">", i)
        try: return [float(x) for x in s[a + 1:b].replace("(float)", "").split(",")]
        except ValueError: return []

    def set_cover(self, sample):
        ok, mi = sample.get_buffer().map(Gst.MapFlags.READ)
        if not ok: return
        try:
            l = GdkPixbuf.PixbufLoader(); l.write(bytes(mi.data)); l.close(); self.screen.cover = l.get_pixbuf(); self.screen.queue_draw()
        except GLib.Error: pass
        finally: sample.get_buffer().unmap(mi)

    def measure(self):
        ok, n = self.pipe.query_duration(Gst.Format.TIME); self.length = n if ok else 0
        q = Gst.Query.new_seeking(Gst.Format.TIME); self.can_seek = self.pipe.query(q) and q.parse_seeking()[1]
        was = self.video; self.video = self.pipe.get_property("n-video") > 0
        if self.length:
            it = self.row_iter()
            if it: self.store.set_value(it, TIME, clock(self.length))
        if self.video and not was:
            pad = self.pipe.emit("get-video-pad", 0); caps = pad and pad.get_current_caps()
            if caps:
                t = caps.to_string(); num = lambda k: [int(x) for x in re.search(k + r"=\(\w+\)(\d+)(?:/(\d+))?", t + ", " + k + "=(x)1/1").groups() if x]
                (w,), (h,), (n, d) = num("width")[:1], num("height")[:1], num("pixel-aspect-ratio")
                w = w * n // max(1, d)
                if (w, h) != self.size: self.size = w, h; self.fit(1)
        self.failed = 0
        for n in ("half", "normal", "double", "full-screen"): self.enable(n, self.video)
        self.lcd.queue_draw(); self.screen.queue_draw(); self.tell_mpris()

    def fit(self, k):
        """Size the window to the movie."""
        if not self.size or self.full or self.is_maximized(): return
        w, h = self.size; a = self.get_screen().get_display().get_monitor_at_window(self.get_window()).get_workarea()
        rest = self.controls.get_allocated_height() + (self.list.get_allocated_height() if self.list.get_visible() else 0) + 60
        k = min(k, (a.width - 60) / w, (a.height - rest) / h); w, h = max(320, int(w * k)), max(150, int(h * k))
        if self.list.get_visible(): self.act_playlist()
        self.resize(w, h + self.controls.get_allocated_height())

    def trouble(self, e):
        name = self.title_text(); self.want = "stopped"; self.failed += 1; self.update()
        miss = e.matches(Gst.CoreError.quark(), Gst.CoreError.MISSING_PLUGIN) or e.matches(Gst.StreamError.quark(), Gst.StreamError.CODEC_NOT_FOUND)
        if self.failed < min(5, len(self.store)): self.step(1); return                # skip a bad track, but not for ever
        alert(self, "“%s” cannot be played." % name, "The package gstreamer1.0-libav or gstreamer1.0-plugins-ugly may be needed for this kind of file." if miss else e.message)

    # --- the list
    def append(self, paths, play=False):
        first = len(self.store)
        for p in expand(paths):
            uri = p if "://" in p else GLib.filename_to_uri(p)
            self.store.append(["", os.path.splitext(os.path.basename(p))[0] or p, "", "", uri])
        self.order = []
        if play and len(self.store) > first: self.play_row(Gtk.TreePath(first))
        elif play and paths: alert(self, "There is nothing to play here.", "None of the files are music or movies.")
        self.update()

    def row_iter(self):
        for r in self.store:
            if r[NOW]: return r.iter

    def play_row(self, path):
        for r in self.store: r[NOW] = ""
        it = self.store.get_iter(path); self.store.set_value(it, NOW, "▶"); self.load(self.store.get_value(it, URI))

    def load(self, uri):
        self.pipe.set_state(Gst.State.NULL)
        self.uri, self.tags, self.length, self.video, self.screen.cover, self.screen.levels = uri, {}, 0, False, None, [0.0] * BANDS
        self.pipe.set_property("uri", uri); self.want = "playing"; self.pipe.set_state(Gst.State.PLAYING)
        if self.speed != 1: GLib.timeout_add(300, lambda: self.seek(self.position()) and False)
        path = Gio.File.new_for_uri(uri).get_path()
        if path and os.path.exists(path): self.app.remember(path)
        if path:
            for n in ("cover.jpg", "folder.jpg", "Cover.jpg", "Folder.jpg", "front.jpg", "cover.png"):
                c = os.path.join(os.path.dirname(path), n)
                if os.path.exists(c):
                    try: self.screen.cover = GdkPixbuf.Pixbuf.new_from_file_at_size(c, 600, 600)
                    except GLib.Error: pass
                    break
        self.retitle(); self.update(); self.screen.queue_draw()

    def step(self, by):
        n = len(self.store)
        if not n: return
        it = self.row_iter(); now = self.store.get_path(it).get_indices()[0] if it else -1
        if self.shuffle:
            if sorted(self.order) != list(range(n)): self.order = random.sample(range(n), n); now in self.order and (self.order.remove(now), self.order.insert(0, now))
            k = (self.order.index(now) if now in self.order else -1) + by
            if not 0 <= k < n:
                if self.repeat != "all": self.act_stop(); return
                self.order = random.sample(range(n), n); k = 0
            to = self.order[k]
        else:
            to = now + by
            if not 0 <= to < n:
                if self.repeat != "all": self.act_stop(); return
                to %= n
        self.play_row(Gtk.TreePath(to))

    def ended(self):
        if self.repeat == "one": self.seek(0); return
        self.step(1)

    def retitle(self):
        it = self.row_iter()
        if it and self.tags.get("title"): self.store.set_value(it, TITLE, self.tags["title"])
        if it and self.tags.get("artist"): self.store.set_value(it, ARTIST, self.tags["artist"])
        self.set_title(self.title_text() if self.uri else "Player"); self.lcd.queue_draw(); self.tell_mpris()

    def title_text(self):
        if not self.uri: return "Player"
        it = self.row_iter()
        return self.tags.get("title") or (self.store.get_value(it, TITLE) if it else os.path.basename(self.uri))

    def sub_text(self):
        if not self.uri: return "Open or drop some music or a movie"
        return " — ".join(self.tags[k] for k in ("artist", "album") if self.tags.get(k))

    # --- commands
    def position(self): ok, n = self.pipe.query_position(Gst.Format.TIME); return n if ok else 0

    def seek(self, ns):
        self.pipe.seek(self.speed, Gst.Format.TIME, Gst.SeekFlags.FLUSH | Gst.SeekFlags.ACCURATE, Gst.SeekType.SET, int(max(0, min(ns, self.length or ns))), Gst.SeekType.NONE, 0)
        self.app.mpris.seeked(ns)

    def act_play(self):
        if self.want == "playing": self.want = "paused"; self.pipe.set_state(Gst.State.PAUSED)
        elif self.uri and self.want == "paused": self.want = "playing"; self.pipe.set_state(Gst.State.PLAYING)
        elif len(self.store):
            _, rows = self.tree.get_selection().get_selected_rows(); it = self.row_iter()
            self.play_row(rows[0] if rows else self.store.get_path(it) if it else Gtk.TreePath(0))
        else: self.app.act_open()
        self.update()

    def act_stop(self): self.pipe.set_state(Gst.State.NULL); self.want = "stopped"; self.length = 0; self.screen.levels = [0.0] * BANDS; self.update(); self.screen.queue_draw()
    def act_next(self): self.step(1)
    def act_previous(self): self.seek(0) if self.position() > 3 * Gst.SECOND else self.step(-1)
    def act_ahead(self): self.seek(self.position() + 10 * Gst.SECOND)
    def act_back(self): self.seek(self.position() - 10 * Gst.SECOND)
    def act_louder(self): self.vol.set_value(self.vol.get_value() + .05)
    def act_quieter(self): self.vol.set_value(self.vol.get_value() - .05)
    def act_mute(self, on): self.pipe.set_property("mute", on)
    def act_shuffle(self, on): self.shuffle = on; self.order = []; conf.set("player", "shuffle", on)
    def act_repeat(self, v): self.repeat = v; conf.set("player", "repeat", v)
    def act_speed(self, v): self.speed = float(v); self.uri and self.want != "stopped" and self.seek(self.position())
    def act_half(self): self.fit(.5)
    def act_normal(self): self.fit(1)
    def act_double(self): self.fit(2)

    def volumed(self, s):
        self.pipe.set_property("volume", s.get_value() ** 3)
        if not self.quiet: self.quiet = GLib.timeout_add(800, self.keep_volume)

    def keep_volume(self): self.quiet = 0; conf.set("player", "volume", round(self.vol.get_value(), 2)); self.tell_mpris(); return False

    def act_playlist(self):
        on = not self.list.get_visible(); h = self.list.get_allocated_height() if not on else 170
        self.list.set_visible(on); w, H = self.get_size(); self.resize(w, H + (h if on else -h))

    def act_full_screen(self): (self.unfullscreen if self.full else self.fullscreen)()

    def stated(self, w, e):
        full = bool(e.new_window_state & Gdk.WindowState.FULLSCREEN)
        if full == self.full: return False
        self.full = full
        if full: self.had_list = self.list.get_visible(); self.list.hide(); self.wake()
        else: self.list.set_visible(self.had_list); self.controls.show(); self.screen.get_window().set_cursor(None)
        return False

    def wake(self):
        """In full screen the controls and pointer hide until the mouse moves."""
        if not self.full: return
        self.controls.show(); self.screen.get_window().set_cursor(None); self.awake = GLib.get_monotonic_time()

        def rest():
            if self.full and GLib.get_monotonic_time() - self.awake > 2400000 and self.want == "playing": self.controls.hide(); self.screen.get_window().set_cursor(Gdk.Cursor.new_from_name(self.get_display(), "none"))
            return False
        GLib.timeout_add(2500, rest)

    def clicked(self, w, e):
        if e.button == 1 and e.type == Gdk.EventType._2BUTTON_PRESS and self.video: self.act_full_screen()
        elif e.button == 3:
            m = Gtk.Menu.new_from_model(build_menu([("Play or Pause", "win.play"), ("Next", "win.next"), ("Previous", "win.previous"), None, ("Full Screen", "win.full-screen"), ("Playlist", "win.playlist"), None, *self.app.streams(self)])); m.attach_to_widget(self, None); m.popup_at_pointer(e)
        return True

    def wheel(self, w, e):
        ok, d = e.get_scroll_direction()
        if ok and d in (Gdk.ScrollDirection.UP, Gdk.ScrollDirection.DOWN): self.vol.set_value(self.vol.get_value() + (.05 if d == Gdk.ScrollDirection.UP else -.05))
        return True

    def key(self, w, e):
        if e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.MOD4_MASK): return False
        f = {Gdk.KEY_space: self.act_play, Gdk.KEY_Right: self.act_ahead, Gdk.KEY_Left: self.act_back, Gdk.KEY_f: self.act_full_screen, Gdk.KEY_Delete: self.act_remove}.get(e.keyval)
        if e.keyval == Gdk.KEY_Escape and self.full: f = self.act_full_screen
        if f: f()
        return bool(f)

    def act_remove(self):
        _, rows = self.tree.get_selection().get_selected_rows()
        for p in reversed(rows): self.store.remove(self.store.get_iter(p))
        self.order = []; self.update()

    def act_clear(self): self.act_stop(); self.uri = None; self.store.clear(); self.retitle(); self.update()

    def act_save_list(self):
        def go(p):
            if not p.lower().endswith((".m3u", ".m3u8")): p += ".m3u8"
            base = os.path.dirname(p)
            try:
                with open(p, "w", encoding="utf-8") as f:
                    f.write("#EXTM3U\n")
                    for r in self.store:
                        q = Gio.File.new_for_uri(r[URI]).get_path(); f.write("#EXTINF:-1,%s\n%s\n" % (" - ".join(x for x in (r[ARTIST], r[TITLE]) if x), os.path.relpath(q, base) if q and q.startswith(base + "/") else q or r[URI]))
            except OSError as e: alert(self, "The playlist could not be saved.", e.strerror)
        file_dialog(self, save=True, name="Playlist.m3u8", done=go)

    def listmenu(self, w, e):
        if e.button != 3: return False
        r = w.get_path_at_pos(int(e.x), int(e.y))
        if r and not w.get_selection().path_is_selected(r[0]): w.set_cursor(r[0], None, False)
        m = Gtk.Menu.new_from_model(build_menu([("Remove from Playlist", "win.remove"), ("Clear Playlist", "win.clear"), None, ("Save Playlist…", "win.save-list")])); m.attach_to_widget(self, None); m.popup_at_pointer(e)
        return True

    # --- keeping things in step
    def tick(self):
        if self.want == "playing": self.lcd.queue_draw()
        return True

    def update(self):
        on = self.want == "playing"
        self.b_play.im.set_from_icon_name("media-playback-pause" if on else "media-playback-start", Gtk.IconSize.INVALID); self.b_play.im.set_pixel_size(44); self.b_play.set_tooltip_text("Pause" if on else "Play")
        some = len(self.store) > 0
        for b in (self.b_prev, self.b_next): b.set_sensitive(some)
        for n in ("next", "previous", "stop", "ahead", "back", "save-list", "clear"): self.enable(n, some)
        if on and self.video and not self.inhibit: self.inhibit = self.app.inhibit(self, Gtk.ApplicationInhibitFlags.IDLE, "Playing a movie")
        elif self.inhibit and not (on and self.video): self.app.uninhibit(self.inhibit); self.inhibit = 0
        self.lcd.queue_draw(); self.tell_mpris()

    def tell_mpris(self): self.app.mpris.changed()

    def gone(self, *a):
        GLib.source_remove(self.timer); self.pipe.get_bus().remove_signal_watch(); self.pipe.set_state(Gst.State.NULL)
        if self.inhibit: self.app.uninhibit(self.inhibit)
        self.uri = None; self.want = "stopped"; self.app.mpris.changed()


XML = """<node><interface name='org.mpris.MediaPlayer2'><method name='Raise'/><method name='Quit'/><property name='CanQuit' type='b' access='read'/><property name='CanRaise' type='b' access='read'/><property name='HasTrackList' type='b' access='read'/><property name='Identity' type='s' access='read'/><property name='DesktopEntry' type='s' access='read'/><property name='SupportedUriSchemes' type='as' access='read'/><property name='SupportedMimeTypes' type='as' access='read'/></interface>
<interface name='org.mpris.MediaPlayer2.Player'><method name='Next'/><method name='Previous'/><method name='Pause'/><method name='PlayPause'/><method name='Stop'/><method name='Play'/><method name='Seek'><arg type='x' direction='in'/></method><method name='SetPosition'><arg type='o' direction='in'/><arg type='x' direction='in'/></method><method name='OpenUri'><arg type='s' direction='in'/></method><signal name='Seeked'><arg type='x'/></signal>
<property name='PlaybackStatus' type='s' access='read'/><property name='Rate' type='d' access='read'/><property name='Metadata' type='a{sv}' access='read'/><property name='Volume' type='d' access='readwrite'/><property name='Position' type='x' access='read'/><property name='MinimumRate' type='d' access='read'/><property name='MaximumRate' type='d' access='read'/><property name='CanGoNext' type='b' access='read'/><property name='CanGoPrevious' type='b' access='read'/><property name='CanPlay' type='b' access='read'/><property name='CanPause' type='b' access='read'/><property name='CanSeek' type='b' access='read'/><property name='CanControl' type='b' access='read'/></interface></node>"""
PATH, PLAYER = "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player"


class Mpris:
    """Lets media keys, panels and phones control the player."""

    def __init__(self, app):
        self.app, self.bus, self.last = app, None, None
        try: self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        except GLib.Error: return
        for i in Gio.DBusNodeInfo.new_for_xml(XML).interfaces: self.bus.register_object(PATH, i, self.call, self.prop, self.put)
        Gio.bus_own_name_on_connection(self.bus, "org.mpris.MediaPlayer2.cheetah", Gio.BusNameOwnerFlags.NONE, None, None)

    def win(self): return self.app.player()

    def values(self):
        w = self.win(); on = bool(w and w.uri); m = {}
        if on:
            m = {"mpris:trackid": GLib.Variant("o", "/org/cheetah/Player/track"), "xesam:title": GLib.Variant("s", w.title_text()), "xesam:url": GLib.Variant("s", w.uri)}
            if w.length: m["mpris:length"] = GLib.Variant("x", w.length // 1000)
            if w.tags.get("artist"): m["xesam:artist"] = GLib.Variant("as", [w.tags["artist"]])
            if w.tags.get("album"): m["xesam:album"] = GLib.Variant("s", w.tags["album"])
        some = bool(w and len(w.store)); V = GLib.Variant
        return {"PlaybackStatus": V("s", w.want.capitalize() if w else "Stopped"), "Metadata": V("a{sv}", m), "Volume": V("d", w.vol.get_value() if w else 0.0), "CanGoNext": V("b", some), "CanGoPrevious": V("b", some), "CanPlay": V("b", some), "CanPause": V("b", some), "CanSeek": V("b", on),
                "Rate": V("d", w.speed if w else 1.0)}

    def prop(self, c, s, p, i, n):
        V, w = GLib.Variant, self.win()
        fixed = {"CanQuit": V("b", True), "CanRaise": V("b", True), "HasTrackList": V("b", False), "Identity": V("s", "Player"), "DesktopEntry": V("s", "org.cheetah.Player"), "SupportedUriSchemes": V("as", ["file", "http", "https"]), "SupportedMimeTypes": V("as", []), "MinimumRate": V("d", .5), "MaximumRate": V("d", 2.0), "CanControl": V("b", True)}
        if n == "Position": return V("x", w.position() // 1000 if w and w.uri else 0)
        return fixed.get(n) or self.values().get(n)

    def put(self, c, s, p, i, n, v):
        w = self.win()
        if n == "Volume" and w: w.vol.set_value(v.get_double()); return True
        return False

    def call(self, c, s, p, i, m, args, inv):
        w = self.win(); a = args.unpack()
        if m == "Quit": self.app.act_quit()
        elif m == "OpenUri": self.app.open_files([Gio.File.new_for_uri(a[0]).get_path() or a[0]])
        elif w:
            if m == "Raise": w.present()
            elif m == "PlayPause": w.act_play()
            elif m == "Play": w.want != "playing" and w.act_play()
            elif m == "Pause": w.want == "playing" and w.act_play()
            elif m == "Stop": w.act_stop()
            elif m == "Next": w.act_next()
            elif m == "Previous": w.act_previous()
            elif m == "Seek": w.seek(w.position() + a[0] * 1000)
            elif m == "SetPosition": w.seek(a[1] * 1000)
        inv.return_value(None)

    def changed(self):
        if not self.bus: return
        v = self.values(); k = str({n: x.print_(False) for n, x in v.items()})
        if k == self.last: return
        self.last = k; self.bus.emit_signal(None, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged", GLib.Variant("(sa{sv}as)", (PLAYER, v, [])))

    def seeked(self, ns): self.bus and self.bus.emit_signal(None, PATH, PLAYER, "Seeked", GLib.Variant("(x)", (int(max(0, ns)) // 1000,)))


class Player(DocApp):
    ident, name, icon, blurb = "org.cheetah.Player", "Player", "cheetah-player", "Plays music and movies."
    help_topic = "apps"
    filters = (("Music and Movies", tuple("*" + e for e in AUDIO + VIDEO + LISTS)),)

    def do_startup(self): Gst.init(None); self.mpris = Mpris(self); DocApp.do_startup(self)

    def menus(self):
        return [("File", [("Open…", "app.open", "<Primary>o"), ("Open Location…", "app.location", "<Primary>u"), ("Open Recent", self.recents), None, ("Save Playlist…", "win.save-list", "<Primary>s"), None, ("Close", "win.close", "<Primary>w")]),
                ("Controls", [("Play or Pause", "win.play", "<Primary>p"), ("Stop", "win.stop", "<Primary>period"), ("Next", "win.next", "<Primary>Right"), ("Previous", "win.previous", "<Primary>Left"), None, ("Ahead 10 Seconds", "win.ahead"), ("Back 10 Seconds", "win.back"),
                              ("Speed", [("Half", "win.speed::0.5"), ("Three Quarters", "win.speed::0.75"), ("Normal", "win.speed::1.0"), ("One and a Quarter", "win.speed::1.25"), ("One and a Half", "win.speed::1.5"), ("Double", "win.speed::2.0")]), None,
                              ("Shuffle", "win.shuffle"), ("Repeat", [("Off", "win.repeat::none"), ("All", "win.repeat::all"), ("One", "win.repeat::one")]), None, ("Louder", "win.louder", "<Primary>Up"), ("Quieter", "win.quieter", "<Primary>Down"), ("Mute", "win.mute", "<Primary><Alt>Down")]),
                ("View", [("Half Size", "win.half", "<Primary>0"), ("Normal Size", "win.normal", "<Primary>1"), ("Double Size", "win.double", "<Primary>2"), ("Full Screen", "win.full-screen", "<Primary>f"), None, ("Playlist", "win.playlist", "<Primary>l"), ("Remove from Playlist", "win.remove"), ("Clear Playlist", "win.clear")]), WINDOW, HELP]

    def streams(self, w):
        """Menus for the soundtracks and subtitles of the current movie."""
        out = []
        for kind, title in (("audio", "Sound Track"), ("text", "Subtitles")):
            n = w.pipe.get_property("n-" + kind)
            if n < (2 if kind == "audio" else 1): continue
            rows = []
            for i in range(n):
                t = w.pipe.emit("get-%s-tags" % kind, i); lang = t and t.get_string("language-name") or (False, ""); code = t and t.get_string("language-code") or (False, "")
                rows.append((lang[1] or code[1] or "Track %d" % (i + 1), "app.stream::%s:%d" % (kind, i)))
            if kind == "text": rows += [None, ("Off", "app.stream::text:-1")]
            out.append((title, rows))
        return out or [("Repeat All", "win.repeat::all")]

    states = {"stream": ""}

    def act_stream(self, v):
        kind, n = v.split(":"); w = self.player(); n = int(n)
        if not w: return
        TEXT = 4                                                    # GST_PLAY_FLAG_TEXT
        f = int(w.pipe.get_property("flags"))
        if kind == "text": Gst.util_set_object_arg(w.pipe, "flags", "0x%x" % (f & ~TEXT if n < 0 else f | TEXT))
        if n >= 0: w.pipe.set_property("current-" + kind, n)

    def player(self): return next((w for w in self.get_windows() if isinstance(w, PlayerWindow)), None)
    def new_window(self): (self.player() or PlayerWindow(self)).present()

    def open_files(self, paths, options=()):
        w = self.player() or PlayerWindow(self); w.present()
        w.append(paths, play="--enqueue" not in options or not w.uri)

    def act_location(self): ask_text(self.player(), "Open Location", "https://", "Open", lambda t: t.strip() and self.open_files([t.strip()]), detail="The address of a stream, a file on the web or a playlist.")


def main(): run(Player())


if __name__ == "__main__": main()
