"""Player: music and movies.

cheetah-player [--enqueue] [FILE|FOLDER|URL …]

A movie fills the window, with a controller under it (over it in full screen).
Music gets the display strip and the list. cheetah/media.py does the playing."""
import json
import math
import os

import cairo

from .. import disc, webvideo
from ..config import conf, path as config_path
from ..docapp import DocApp, takes_files
from ..media import AUDIO, LISTS, SECOND, SUBTITLES, VIDEO, Engine, Order, Teller, clock, expand, subtitles_for
from ..mpris import Mpris
from ..ui import HELP, WINDOW, Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, Window, accent_rgb, alert, ask_text, css, file_dialog, fill_menu, hbox, label, popup, rounded, run, scrolled, themed_icon, vbox

BANDS = 24
COLS = ICON, TITLE, ARTIST, ALBUM, TIME, URI, NS = range(7)
PLAYING, PAUSED = "audio-volume-high-symbolic", "audio-volume-muted-symbolic"
NONE = "app.none"                                                    # an action nobody has: a line in a menu that only says something
COVERS = ("cover.jpg", "folder.jpg", "front.jpg", "cover.png", "folder.png", "front.png")


class Track(Gtk.DrawingArea):
    """Something with a line to drag along: the base of the display strip and the movie controller's timeline."""
    grip = 22                                                       # how much of the bottom takes the pointer

    def __init__(self, win, w, h):
        super().__init__(hexpand=True, valign=Gtk.Align.CENTER)
        self.win, self.drag, self.over, self.seen = win, None, None, None
        self.set_size_request(w, h)
        M = Gdk.EventMask
        self.add_events(M.BUTTON_PRESS_MASK | M.BUTTON_RELEASE_MASK | M.POINTER_MOTION_MASK | M.LEAVE_NOTIFY_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("motion-notify-event", self.motion), ("button-release-event", self.release), ("leave-notify-event", self.leave)): self.connect(s, f)

    def place(self):
        n = self.win.engine.length
        if n <= 0: return 0
        return min(1, max(0, self.drag if self.drag is not None else self.win.position() / n))

    def tick(self):
        """Draw again only when a digit or the marker would move."""
        n = self.win.engine.length; a, b = self.span(); p = self.place()
        now = int(p * n // SECOND), int(p * (b - a))
        if now != self.seen: self.seen = now; self.queue_draw()

    def at(self, x): a, b = self.span(); return min(1, max(0, (x - a) / max(1, b - a)))
    def hit(self, e): a, b = self.span(); return self.win.engine.length > 0 and self.win.engine.can_seek and a - 8 <= e.x <= b + 8 and e.y > self.get_allocated_height() - self.grip

    def press(self, w, e):
        if e.button == 1 and self.hit(e): self.drag = self.at(e.x); self.win.engine.scrub(self.drag * self.win.engine.length); self.queue_draw()
        return True

    def motion(self, w, e):
        if self.drag is not None: self.drag = self.at(e.x); self.win.engine.scrub(self.drag * self.win.engine.length); self.queue_draw(); return True
        over = clock(self.at(e.x) * self.win.engine.length) if self.hit(e) else None
        if over != self.over: self.over = over; self.set_tooltip_text(over)
        return False

    def release(self, w, e):
        if self.drag is not None: ns = self.drag * self.win.engine.length; self.win.engine.end_scrub(ns); self.win.sought(ns); self.drag = None; self.queue_draw()
        return True

    def leave(self, w, e): self.over = None; return False

    def words(self, cr, t, x, y, size, right=False):
        cr.select_font_face("Lucida Grande, DejaVu Sans", 0, 0); cr.set_font_size(size)
        cr.move_to(x - (cr.text_extents(t).x_advance if right else 0), y); cr.show_text(t)


class Lcd(Track):
    """The display strip of the music player: cover, title, artist, time."""

    def __init__(self, win): super().__init__(win, 220, 54); self.art = None; self.lay = None

    def span(self): return 58 + (48 if self.art else 0), self.get_allocated_width() - 58

    def set_art(self, pb):
        self.art = None
        if pb: k = 42 / max(pb.get_width(), pb.get_height()); s = self.get_scale_factor(); self.art = Gdk.cairo_surface_create_from_pixbuf(pb.scale_simple(max(1, round(pb.get_width() * k * s)), max(1, round(pb.get_height() * k * s)), GdkPixbuf.InterpType.BILINEAR), s, None)
        self.queue_draw()

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height(); p = self.win; left = 54 if self.art else 10
        rounded(cr, .5, .5, W - 1, H - 1, 6)
        g = cairo.LinearGradient(0, 0, 0, H)
        for o, c in ((0, (.76, .79, .68)), (.10, (.91, .93, .84)), (.5, (.90, .92, .82)), (.51, (.86, .89, .77)), (1, (.95, .96, .90))): g.add_color_stop_rgb(o, *c)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.45, .47, .42); cr.set_line_width(1); cr.stroke()
        if self.art:
            cr.set_source_surface(self.art, 6, 6); cr.paint()
        lay = self.lay = self.lay or self.create_pango_layout("")
        lay.set_width((W - left - 10) * Pango.SCALE); lay.set_alignment(Pango.Alignment.CENTER); lay.set_ellipsize(Pango.EllipsizeMode.END)
        from gi.repository import PangoCairo
        cr.set_source_rgb(.12, .14, .10)
        for t, y, size, bold in ((p.title_text(), 4, 12, True), (p.sub_text(), 20, 10, False)):
            f = self.get_pango_context().get_font_description().copy(); f.set_absolute_size(size * Pango.SCALE); f.set_weight(Pango.Weight.BOLD if bold else Pango.Weight.NORMAL)
            lay.set_font_description(f); lay.set_text(t, -1); cr.move_to(left, y); PangoCairo.show_layout(cr, lay)
        n = p.engine.length
        if n <= 0: return
        a, b = self.span(); y = H - 11; pos = self.place()
        self.words(cr, clock(pos * n), a - 8, y + 3.5, 9, True); self.words(cr, "-" + clock(n * (1 - pos)), b + 8, y + 3.5, 9)
        cr.set_source_rgb(.30, .32, .27); cr.rectangle(a + .5, y - 3.5, b - a - 1, 7); cr.stroke()
        cr.set_source_rgba(.30, .32, .27, .55); cr.rectangle(a + 1, y - 3, (b - a - 2) * pos, 6); cr.fill()
        x = a + (b - a) * pos
        cr.move_to(x, y - 6); cr.line_to(x + 6, y); cr.line_to(x, y + 6); cr.line_to(x - 6, y); cr.close_path(); cr.set_source_rgb(.14, .16, .12); cr.fill()


class Timeline(Track):
    """The groove under a movie, with the time on either side."""
    grip = 24

    def __init__(self, win): super().__init__(win, 200, 24)

    def span(self): return 58, self.get_allocated_width() - 58

    def draw(self, w, cr):
        n = self.win.engine.length; a, b = self.span(); y = self.get_allocated_height() / 2; pos = self.place()
        ink = self.get_style_context().get_color(self.get_state_flags())
        Gdk.cairo_set_source_rgba(cr, ink)
        self.words(cr, clock(pos * n), a - 12, y + 4, 10.5, True); self.words(cr, "-" + clock(n * (1 - pos)) if n else "0:00", b + 12, y + 4, 10.5)
        c = accent_rgb()
        rounded(cr, a - 3.5, y - 4, b - a + 7, 8, 4)
        g = cairo.LinearGradient(0, y - 4, 0, y + 4); g.add_color_stop_rgb(0, .52, .53, .55); g.add_color_stop_rgb(.4, .80, .81, .83); g.add_color_stop_rgb(1, .94, .94, .95)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.42, .43, .46); cr.set_line_width(1); cr.stroke()
        if n <= 0: return
        x = a + (b - a) * pos
        if x > a:
            rounded(cr, a - 3, y - 3.5, x - a + 3, 7, 3.5)
            g = cairo.LinearGradient(0, y - 4, 0, y + 4); g.add_color_stop_rgb(0, *(k * .75 for k in c)); g.add_color_stop_rgb(.45, *c); g.add_color_stop_rgb(1, *(min(1, k + .45) for k in c)); cr.set_source(g); cr.fill()
        cr.arc(x, y + 1, 7.5, 0, 7); cr.set_source_rgba(0, 0, 0, .25); cr.fill()
        cr.arc(x, y, 7, 0, 7)
        g = cairo.LinearGradient(0, y - 7, 0, y + 7)
        for o, v in ((0, 1), (.45, .88), (.5, .74), (1, .97)): g.add_color_stop_rgb(o, v, v, v + .02 if v < .97 else v)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.38, .39, .43); cr.stroke()


class Glyph(Gtk.ToggleButton):
    """A small square button with a drawn sign: shuffle, repeat, list, bars, talk or full screen."""

    def __init__(self, sign, tip, fn):
        super().__init__(can_focus=False, tooltip_text=tip, valign=Gtk.Align.CENTER)
        self.get_style_context().add_class("square"); self.sign, self.one = sign, False
        a = self.area = Gtk.DrawingArea(); a.set_size_request(16, 12); a.connect("draw", self.paint); self.add(a)
        self.hid = self.connect("toggled", lambda b: fn())

    def show_on(self, on, one=False):
        """Change how it looks without acting."""
        self.handler_block(self.hid); self.set_active(on); self.handler_unblock(self.hid); self.one = one; self.area.queue_draw()

    def paint(self, w, cr):
        Gdk.cairo_set_source_rgba(cr, w.get_style_context().get_color(w.get_state_flags())); cr.set_line_width(1.4)
        head = lambda x, y, d=1: (cr.move_to(x, y - 3), cr.line_to(x + 4 * d, y), cr.line_to(x, y + 3), cr.close_path(), cr.fill())
        if self.sign == "shuffle":
            for a, b in ((3, 9), (9, 3)): cr.move_to(0, a); cr.line_to(3, a); cr.curve_to(7, a, 6, b, 11, b); cr.stroke(); head(11, b)
        elif self.sign == "repeat":
            cr.move_to(10, 2.7); cr.line_to(4, 2.7); cr.arc_negative(4, 6, 3.3, -math.pi / 2, math.pi / 2); cr.line_to(11, 9.3); cr.arc_negative(11, 6, 3.3, math.pi / 2, -.3); cr.stroke(); head(8, 2.7)
            if self.one: cr.select_font_face("DejaVu Sans", 0, 1); cr.set_font_size(7); cr.move_to(5.6, 8.6); cr.show_text("1")
        elif self.sign == "list":
            for y in (2, 6, 10): cr.rectangle(1, y - 1, 2, 2); cr.rectangle(5, y - .7, 10, 1.4)
            cr.fill()
        elif self.sign == "bars":
            for x, h in ((1, 5), (4.6, 11), (8.2, 8), (11.8, 4)): cr.rectangle(x, 12 - h, 2.6, h)
            cr.fill()
        elif self.sign == "talk":
            rounded(cr, 1.2, .7, 13.6, 8.4, 2.4); cr.stroke(); cr.move_to(4, 9); cr.line_to(4, 12); cr.line_to(7.6, 9); cr.close_path(); cr.fill()
            for x, y, n in ((4, 3.4, 5), (10, 3.4, 2), (4, 6, 2), (7, 6, 5)): cr.rectangle(x, y - .6, n, 1.2)
            cr.fill()
        else:
            cr.rectangle(1.5, 1.5, 13, 9); cr.stroke(); cr.rectangle(4, 4, 5, 4); cr.fill()


class Screen(Gtk.DrawingArea):
    """Where movies show; for music, the cover and dancing bars."""

    def __init__(self, win):
        super().__init__(hexpand=True, vexpand=True)
        self.win, self.levels, self.cover = win, [0.0] * BANDS, None
        self.set_size_request(320, 120)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.SCROLL_MASK)
        self.connect("draw", self.draw); self.connect("size-allocate", lambda *a: self.tell_size()); self.timer = 0

    def tell_size(self):
        """While the window is being dragged larger the frames are stretched; new ones are asked for once it rests."""
        if self.timer: GLib.source_remove(self.timer)

        def rest():
            if self.win.keep_shape(): return True
            self.timer = 0; k = self.get_scale_factor(); self.win.engine.show_in(self.get_allocated_width() * k, self.get_allocated_height() * k)
            return False
        self.timer = GLib.timeout_add(120, rest)

    def write(self, cr, text, x, y, w, h):
        """Subtitles, at the bottom of a picture of that place and size: white with a dark rim, to be read on anything."""
        from gi.repository import PangoCairo
        lay = self.create_pango_layout(""); lay.set_markup(text); size = max(11, h * .052)
        f = self.get_pango_context().get_font_description().copy(); f.set_absolute_size(size * Pango.SCALE); f.set_weight(Pango.Weight.SEMIBOLD); lay.set_font_description(f)
        lay.set_width(int(w * .9 * Pango.SCALE)); lay.set_alignment(Pango.Alignment.CENTER); lay.set_wrap(Pango.WrapMode.WORD_CHAR)
        cr.save(); cr.move_to(x + w * .05, y + h - lay.get_pixel_size()[1] - h * .05)
        PangoCairo.layout_path(cr, lay); cr.set_line_join(cairo.LINE_JOIN_ROUND)
        cr.set_source_rgba(0, 0, 0, .85); cr.set_line_width(max(2, size * .16)); cr.stroke_preserve(); cr.set_source_rgb(1, 1, 1); cr.fill(); cr.restore()

    def draw(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height(); e = self.win.engine
        if e.video:
            p = e.picture; shape = e.shape
            if not p or not shape: cr.set_source_rgb(0, 0, 0); cr.paint(); return True
            k = min(W / shape[0], H / shape[1]); iw, ih = shape[0] * k, shape[1] * k
            if abs(iw - W) < 2: iw = W                                # no hairline of black when the shapes agree
            if abs(ih - H) < 2: ih = H
            x, y = round((W - iw) / 2), round((H - ih) / 2)
            if iw < W or ih < H: cr.set_source_rgb(0, 0, 0); cr.paint()
            sx, sy = iw / p.get_width(), ih / p.get_height()
            cr.save(); cr.translate(x, y); cr.rectangle(0, 0, iw, ih); cr.clip(); cr.scale(sx, sy); cr.set_source_surface(p, 0, 0)
            f = self.get_scale_factor(); same = abs(sx * f - 1) < .004 and abs(sy * f - 1) < .004
            s = cr.get_source(); s.set_filter(cairo.FILTER_NEAREST if same else cairo.FILTER_BILINEAR); s.set_extend(cairo.EXTEND_PAD)
            cr.set_operator(cairo.OPERATOR_SOURCE); cr.paint(); cr.restore()
            t = e.line()
            if t: self.write(cr, t, x, y, iw, ih)
            return True
        if self.win.film and self.win.asking: cr.set_source_rgb(0, 0, 0); cr.paint(); self.write(cr, "Finding the video…", 0, 0, W, H); return True
        g = cairo.LinearGradient(0, 0, 0, H); g.add_color_stop_rgb(0, .04, .05, .09); g.add_color_stop_rgb(1, .13, .17, .27); cr.set_source(g); cr.paint()
        x0 = 0
        if self.cover:
            s = min(H - 28, W * .4); c = self.cover; k = s / max(c.get_width(), c.get_height())
            cr.save(); cr.translate(16, (H - c.get_height() * k) / 2); cr.scale(k, k); Gdk.cairo_set_source_pixbuf(cr, c, 0, 0); cr.paint(); cr.restore()
            x0 = 16 + c.get_width() * k
        bw = (W - x0 - 32) / BANDS; base = H * .78; c = accent_rgb()
        up, down = cairo.LinearGradient(0, 14, 0, base), cairo.LinearGradient(0, base, 0, H)
        up.add_color_stop_rgb(0, *(min(1, k + .5) for k in c)); up.add_color_stop_rgb(1, *c); down.add_color_stop_rgba(0, *c, .4); down.add_color_stop_rgba(1, *c, 0)
        for n, v in enumerate(self.levels): h = max(2, v * (base - 14)); cr.rectangle(x0 + 17 + n * bw, base - h, bw - 3, h)
        cr.set_source(up); cr.fill()
        for n, v in enumerate(self.levels): cr.rectangle(x0 + 17 + n * bw, base + 2, bw - 3, v * (base - 14) * .4)
        cr.set_source(down); cr.fill()
        return True


class PlayerWindow(Window):
    states = {"shuffle": conf.get("player", "shuffle", False), "repeat": conf.get("player", "repeat", "none"), "mute": False, "speed": "1.0", "visualizer": False, "playlist": True}

    def __init__(self, app):
        super().__init__(app, "Player", 560, 420)
        self.set_size_request(340, 150)
        self.gst, self.disc = Engine(self.told), disc.DiscEngine(self.told)      # files and the web; DVD and Blu-ray
        self.engine = self.gst; self.engine.reading = conf.get("player", "subtitles", True); self.to_place, self.saved_at = False, 0
        self.order = Order(conf.get("player", "shuffle", False), conf.get("player", "repeat", "none"))
        self.teller = Teller(self.learned)
        self.film, self.full, self.quiet, self.failed, self.inhibit, self.resting, self.timer, self.cover_uri = False, False, 0, 0, 0, 0, 0, None
        self.music_size, self.film_list, self.scanning, self.info, self.grown = None, False, 0, None, 0; self.shown_at = 0
        self.asking, self.web = None, {}                              # a page being looked up, and what its film is called
        self.screen, self.lcd, self.line = Screen(self), Lcd(self), Timeline(self)
        self.vol = Gtk.Adjustment(value=float(conf.get("player", "volume", 0.8)), lower=0, upper=1, step_increment=.05, page_increment=.1)
        for e in (self.gst, self.disc): e.set_volume(self.vol.get_value())
        self.vol.connect("value-changed", self.volumed)
        self.plays, self.steps = [], []

        self.b_shuffle, self.b_repeat = Glyph("shuffle", "Shuffle", lambda: self.activate_action("shuffle", None)), Glyph("repeat", "Repeat", self.next_repeat)
        self.b_bars = Glyph("bars", "Visualizer", lambda: self.activate_action("visualizer", None))
        self.b_list, self.b_full = Glyph("list", "Playlist", lambda: self.activate_action("playlist", None)), Glyph("full", "Full Screen", self.act_full_screen)
        self.b_talk = Glyph("talk", "Language and Subtitles", self.talk_menu)
        self.music = hbox(*self.transport(44, 32), self.volume(), (self.lcd,), spacing=6, margin=10)
        self.movie = vbox(self.line, hbox(self.volume(), None, *self.transport(40, 28), None, self.b_talk, self.b_list, self.b_full, spacing=6), spacing=2)
        css("window.film { background: #000; } .controller { padding: 8px; }")                      # stripes under every frame would be painted for nothing
        self.movie.get_style_context().add_class("controller")

        self.store = Gtk.ListStore(str, str, str, str, str, str, float)
        for s in ("row-inserted", "row-deleted", "rows-reordered"): self.store.connect(s, lambda *a: self.order.reset())
        t = self.tree = Gtk.TreeView(model=self.store, reorderable=True, search_column=TITLE)
        t.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE)
        col = Gtk.TreeViewColumn("", Gtk.CellRendererPixbuf(), icon_name=ICON); col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); col.set_fixed_width(22); t.append_column(col)
        for name, c, w in (("Song", TITLE, 200), ("Time", TIME, 54), ("Artist", ARTIST, 130), ("Album", ALBUM, 130)):
            r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END, xalign=1 if c == TIME else 0); col = Gtk.TreeViewColumn(name, r, text=c)
            col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); col.set_fixed_width(w); col.set_resizable(True); col.set_expand(c != TIME); col.set_clickable(True); col.connect("clicked", self.sort_by, c); t.append_column(col)
        t.connect("row-activated", lambda t, p, c: self.play_row(p)); t.connect("button-press-event", self.listmenu)
        self.note = label("Drop music or movies here,\nor choose Open… or Open Location… in the File menu.", "dim-label", x=.5, justify=Gtk.Justification.CENTER, halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER)
        o = Gtk.Overlay(); o.add(scrolled(t)); o.add_overlay(self.note); o.set_overlay_pass_through(self.note, True); o.set_size_request(-1, 110)
        self.count = label("", "aqua-small", x=.5)
        foot = hbox(self.b_shuffle, self.b_repeat, (self.count,), self.b_bars, spacing=4); foot.set_border_width(5); foot.set_margin_end(14)
        self.list = vbox((o,), foot, spacing=0)
        for w in (self.screen, self.movie, self.music, self.list): self.box.pack_start(w, w in (self.screen, self.list), True, 0)
        self.hud = Gtk.Revealer(transition_type=Gtk.RevealerTransitionType.CROSSFADE, halign=Gtk.Align.CENTER, valign=Gtk.Align.END, margin_bottom=40)
        self.plate = Gtk.EventBox(); self.plate.get_style_context().add_class("osd"); self.plate.set_size_request(560, -1); self.hud.add(self.plate); self.overlay.add_overlay(self.hud)
        self.plate.add_events(Gdk.EventMask.POINTER_MOTION_MASK); self.plate.connect("motion-notify-event", lambda *a: self.wake() and False)

        takes_files(self.box, lambda p: self.append(p, play=self.engine.want == "stopped" and not self.asking))
        self.connect("key-press-event", self.key); self.connect("destroy", self.gone); self.connect("window-state-event", self.stated)
        s = self.screen; s.connect("button-press-event", self.clicked); s.connect("motion-notify-event", lambda *a: self.wake() and False); s.connect("scroll-event", self.wheel)
        self.overlay.show_all(); self.hud.hide(); self.arrange(); self.update(); self.show_repeat(); self.b_shuffle.show_on(self.order.shuffle)
        self.show(); self.tree.grab_focus()

    # --- the controls
    def gel(self, icon, size, tip):
        b = Gtk.Button(relief=Gtk.ReliefStyle.NONE, can_focus=False, tooltip_text=tip, valign=Gtk.Align.CENTER); b.get_style_context().add_class("big-tool"); b.get_style_context().add_class("flat")
        b.size = size; b.im = themed_icon(icon, size); b.add(b.im); return b

    def transport(self, big, small):
        """Back, play and ahead. Holding back or ahead down winds through the track."""
        back, play, ahead = self.gel("media-skip-backward", small, "Previous. Hold to go back."), self.gel("media-playback-start", big, "Play"), self.gel("media-skip-forward", small, "Next. Hold to go ahead.")
        play.connect("clicked", lambda b: self.act_play()); self.plays.append(play); self.steps += [back, ahead]
        for b, by, fn in ((back, -1, self.act_previous), (ahead, 1, self.act_next)):
            b.connect("pressed", lambda b, by=by: self.hold_scan(by)); b.connect("released", lambda b: self.end_scan()); b.connect("clicked", lambda b, fn=fn: fn() if self.scanning != -1 else self.end_scan(True))
        return back, play, ahead

    def volume(self):
        s = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=self.vol, draw_value=False, can_focus=False); s.set_size_request(84, -1)
        return hbox(themed_icon("audio-volume-low-symbolic", 16), s, spacing=2, valign=Gtk.Align.CENTER)

    def hold_scan(self, by):
        def scan(): self.act_skip(by * 5); return True

        def begin(): self.scan_id = GLib.timeout_add(220, scan); self.scanning = -1; return False
        if self.engine.length: self.scanning = 1; self.scan_id = GLib.timeout_add(450, begin)

    def end_scan(self, done=False):
        """The button came up. A click after winding does not also change the track."""
        if getattr(self, "scan_id", 0): GLib.source_remove(self.scan_id); self.scan_id = 0
        if done or self.scanning == 1: self.scanning = 0

    # --- the shape of the window
    def arrange(self):
        """Movies: picture, controller, and the list if asked for. Music: display strip and list, with the visualizer on top if asked for."""
        bars = self.lookup_action("visualizer").get_state().unpack()
        for w in (self.movie, self.music):
            if w.get_parent() is self.plate: self.plate.remove(w); self.box.pack_start(w, False, True, 0); self.box.reorder_child(w, 1)
        self.screen.set_visible(self.film or bars); self.b_bars.show_on(bars)
        self.movie.set_visible(self.film); self.music.set_visible(not self.film)
        self.list.set_visible(not self.full and (not self.film or self.film_list)); self.b_list.show_on(self.film_list); self.b_full.show_on(self.full)
        self.box.child_set_property(self.list, "expand", not self.film); self.list.set_size_request(-1, 170 if self.film else -1)      # the picture gets the room, not its list
        self.lookup_action("playlist").set_state(GLib.Variant("b", self.film_list or not self.film)); self.enable("playlist", self.film)
        if self.full:
            w = self.movie if self.film else self.music; self.box.remove(w); self.plate.add(w); self.screen.show(); self.hud.show(); self.wake()
        else: self.hud.hide()
        self.engine.watch_levels(bool((bars or self.full) and not self.film))
        c = self.get_style_context(); (c.add_class if self.film or self.full else c.remove_class)("film")
        c = self.movie.get_style_context(); (c.remove_class if self.full else c.add_class)("background")

    def keep_shape(self):
        """After resizing, a movie's window takes the proportions of the picture again. (GTK's own aspect hint would count the controller too.)"""
        s, w = self.engine.shape, self.get_window()
        if not (self.film and s and w) or self.full or self.film_list or w.get_state() & (Gdk.WindowState.MAXIMIZED | Gdk.WindowState.TILED): return False
        if w.get_device_position(self.get_display().get_default_seat().get_pointer()).mask & Gdk.ModifierType.BUTTON1_MASK: return True          # still being dragged
        W, H = self.get_size(); rest = self.movie.get_preferred_height()[1]; h = round(W * s[1] / s[0]) + rest
        if abs(h - H) > 2: self.resize(W, h)
        return False

    def set_film(self, on):
        if on == self.film: return
        if on: self.music_size = self.get_size()
        self.film = on; self.arrange()
        if not on and self.music_size and not self.full: self.resize(*self.music_size)

    def fit(self, k):
        """Size the window to the movie."""
        s = self.engine.shape
        if not s or not self.film or self.full or self.is_maximized() or not self.get_window(): return
        a = self.get_display().get_monitor_at_window(self.get_window()).get_workarea(); f = self.get_scale_factor()
        rest = self.movie.get_preferred_height()[1] + (170 if self.film_list else 0)
        w, h = s[0] / f, s[1] / f
        k = min(k, (a.width - 40) / w, (a.height - rest - 50) / h); k = max(k, 340 / w, 120 / h)
        self.resize(round(w * k), round(h * k) + rest)

    # --- what the engine tells
    def told(self, what, *a): getattr(self, "on_" + what)(*a)

    def on_frame(self): self.screen.queue_draw()

    def on_shape(self):
        if self.film: self.fit(1)

    def on_measured(self):
        e = self.engine; it = self.row_iter()
        if it and e.length: self.store.set(it, [TIME, NS], [clock(e.length), float(e.length)])
        if self.to_place and e.video and e.length:                      # go on where you left this video, if that is wanted
            self.to_place = False
            at = read_places().get(e.uri) if conf.get("player", "remember", False) else None
            if at and at < e.length: self.seek(at)
        new = e.video and not self.film
        if e.video or e.length or e.want != "stopped": self.set_film(e.video)
        if new: self.fit(1)
        self.failed = 0; self.count_up(); self.update()

    def on_tracks(self): self.app.fill_streams()

    def on_moved(self):
        """The next song began by itself."""
        for r in self.store:
            if r[ICON]: r[ICON] = ""; now = r.path.get_indices()[0]; break
        else: now = -1
        to = self.order.step(now, len(self.store)) if self.order.repeat != "one" else now
        rows = [i for i, r in enumerate(self.store) if r[URI] == self.engine.uri]
        if rows: self.store[to if to in rows else rows[0]][ICON] = PLAYING
        self.fresh_track()

    def on_tags(self):
        it = self.row_iter(); t = self.engine.tags; t.update(self.web)
        if it:
            for k, c in (("title", TITLE), ("artist", ARTIST), ("album", ALBUM)):
                if t.get(k) and self.store.get_value(it, c) != t[k]: self.store.set_value(it, c, t[k])
        self.retitle()

    def on_cover(self, data):
        try: l = GdkPixbuf.PixbufLoader(); l.write(data); l.close(); self.set_cover(l.get_pixbuf())
        except GLib.Error: pass

    def on_levels(self, v):
        if not v or self.film: return
        out = []
        for n in range(BANDS):                                       # wider bands towards the treble, as ears hear
            a = int(len(v) * (2 ** (n / BANDS * 6) - 1) / 63); b = max(a + 1, int(len(v) * (2 ** ((n + 1) / BANDS * 6) - 1) / 63))
            out.append(min(1, max(0, (max(v[a:b]) + 70) / 60)))
        self.screen.levels = [max(o, p - .07) for o, p in zip(out, self.screen.levels)]
        self.screen.queue_draw()

    def on_state(self): self.update()

    def on_ended(self):
        set_place(self.engine.uri, 0)                                   # seen to the end: next time from the start
        if self.order.repeat == "one": self.seek(0); return
        self.step(1)

    def on_error(self, text, missing):
        name = self.title_text(); self.failed += 1; self.update()
        if self.failed < min(5, len(self.store)): self.step(1); return                # skip a bad track, but not for ever
        self.failed = 0
        alert(self, "“%s” cannot be played." % name, "The package gstreamer1.0-libav or gstreamer1.0-plugins-ugly may be needed for this kind of file." if missing else
              text + ("\n\nIf this is a page with a video on it, choose Open Video Page… in the File menu." if (self.uri or "").startswith(("http:", "https:")) else ""))

    # --- the list
    def append(self, paths, play=False):
        first, new = len(self.store), []
        for p in expand([as_disc(p) for p in paths]):
            uri = p if "://" in p else GLib.filename_to_uri(p)
            if webvideo.known(uri): uri = webvideo.page(uri) or uri
            title = disc_name(uri) if disc.is_disc(uri) else webvideo.name_of(uri) if "://" in p else os.path.splitext(os.path.basename(p))[0] or p
            self.store.append(["", title, "", "", "", uri, 0.0])
            if uri.startswith("file:"): new.append(uri)
        if play and len(self.store) > first: self.play_row(Gtk.TreePath(first))
        elif play and paths: alert(self, "There is nothing to play here.", "None of the files are music or movies.")
        self.teller.ask(new); self.count_up(); self.update()

    def learned(self, uri, ns, tags):
        for r in self.store:
            if r[URI] != uri: continue
            if ns and not r[NS]: r[NS] = float(ns); r[TIME] = clock(ns)
            for k, c in (("title", TITLE), ("artist", ARTIST), ("album", ALBUM)):
                if tags.get(k) and r[c] != tags[k]: r[c] = tags[k]
        if not getattr(self, "counting", 0): self.counting = GLib.timeout_add(200, self.count_up)

    def count_up(self):
        self.counting = 0
        n, total = len(self.store), sum(r[NS] for r in self.store)
        self.count.set_text("%d item%s%s" % (n, "" if n == 1 else "s", ", " + clock(total) + " total time" if total else "") if n else ""); self.note.set_visible(not n)
        return False

    def sort_by(self, col, c):
        """A click on a heading puts the list itself in that order, so it also plays that way; a second click turns it round."""
        from ..finder.model import natural
        rows = [(r[NS] if c == TIME else natural(r[c]), i) for i, r in enumerate(self.store)]
        order = [i for _, i in sorted(rows, key=lambda x: x[0])]
        if order == list(range(len(order))): order.reverse()
        if order: self.store.reorder(order)
        self.plan()

    def row_iter(self): return next((r.iter for r in self.store if r[ICON]), None)
    def now(self): it = self.row_iter(); return self.store.get_path(it).get_indices()[0] if it else -1

    def play_row(self, path):
        self.keep_place(); self.to_place = True
        self.stop_asking(); self.web = {}
        it = self.row_iter()
        if it: self.store.set_value(it, ICON, "")
        it = self.store.get_iter(path); self.store.set_value(it, ICON, PLAYING); uri = self.store.get_value(it, URI)
        path = Gio.File.new_for_uri(uri).get_path(); sub = subtitles_for(path) if path and path.lower().endswith(VIDEO) else None
        self.screen.levels = [0.0] * BANDS
        self.use(self.disc if disc.is_disc(uri) else self.gst)
        if webvideo.is_page(uri): self.ask_page(uri); return
        self.engine.load(uri, sub)
        if path and os.path.exists(path): self.app.remember(path)
        self.fresh_track()

    def use(self, engine):
        """Hand over between the two engines; only one holds anything at a time."""
        old = self.engine
        if engine is old: return
        old.stop(); old.uri = None; self.engine = engine
        engine.reading, engine.speed = old.reading, old.speed
        engine.set_volume(self.vol.get_value()); engine.set_mute(self.lookup_action("mute").get_state().unpack())
        a, k = self.screen.get_allocation(), self.get_scale_factor()
        engine.show_in(a.width * k, a.height * k)

    def ask_page(self, uri):
        """A page with a film or a list of them: yt-dlp says where to get it, which takes a few seconds."""
        self.engine.expect(uri); self.asking = webvideo.Lookup(uri, lambda found, why: self.answered(uri, found, why)); self.fresh_track()

    def stop_asking(self):
        if self.asking: self.asking.stop(); self.asking = None

    def answered(self, uri, found, why):
        self.asking = None; it = self.row_iter()
        if it and self.store.get_value(it, URI) != uri: it = None
        if why: self.on_error(why, False); return
        if found.entries:                                            # the films take the place of their list
            if not it: self.act_stop(); return
            at = self.store.get_path(it).get_indices()[0]
            for n, (page, title, s) in enumerate(found.entries): self.store.insert(at + 1 + n, ["", title, "", "", clock(s * SECOND) if s else "", page, float(s * SECOND)])
            self.store.remove(it); self.count_up(); self.play_row(Gtk.TreePath(at)); return
        self.web = {k: v for k, v in (("title", found.title), ("artist", found.artist)) if v}
        if it:
            for k, c in (("title", TITLE), ("artist", ARTIST)):
                if k in self.web: self.store.set_value(it, c, self.web[k])
            if found.seconds: self.store.set(it, [TIME, NS], [clock(found.seconds * SECOND), float(found.seconds * SECOND)])
        self.engine.load(uri, None, found.parts); self.engine.tags.update(self.web); self.count_up(); self.fresh_track()

    def fresh_track(self):
        self.set_cover(None); self.cover_uri = None
        path = Gio.File.new_for_uri(self.engine.uri).get_path()
        if path and not path.lower().endswith(VIDEO):
            try: have = {n.lower(): n for n in os.listdir(os.path.dirname(path))}
            except OSError: have = {}
            c = next((have[n] for n in COVERS if n in have), None)
            if c:
                c = os.path.join(os.path.dirname(path), c)
                try: self.set_cover(GdkPixbuf.Pixbuf.new_from_file_at_size(c, 600, 600)); self.cover_uri = GLib.filename_to_uri(c)
                except GLib.Error: pass
        self.retitle(); self.update(); self.screen.queue_draw()

    def set_cover(self, pb): self.screen.cover = pb; self.lcd.set_art(pb); self.screen.queue_draw()

    def plan(self):
        """Tell the engine what follows, so that songs run on without a gap."""
        k = self.order.peek(self.now(), len(self.store)) if self.engine.want != "stopped" else None
        self.engine.coming = self.store[k][URI] if k is not None and not webvideo.is_page(self.store[k][URI]) and not disc.is_disc(self.store[k][URI]) else None

    def step(self, by):
        k = self.order.step(self.now(), len(self.store), by)
        if k is None: self.act_stop()
        else: self.play_row(Gtk.TreePath(k))

    def retitle(self):
        self.set_title(self.title_text()); self.lcd.queue_draw(); self.app.mpris.changed()

    def title_text(self):
        if not self.uri: return "Player"
        it = self.row_iter()
        return self.tags.get("title") or (self.store.get_value(it, TITLE) if it else webvideo.name_of(self.uri))

    def sub_text(self):
        if not self.uri: return "Open or drop some music or a movie"
        if self.asking: return "Finding the video…"
        return " — ".join(self.tags[k] for k in ("artist", "album") if self.tags.get(k))

    # --- for MPRIS and the drawing
    uri, tags, want, speed, length = (property(lambda s, k=k: getattr(s.engine, k)) for k in ("uri", "tags", "want", "speed", "length"))
    def position(self): return self.engine.position()
    def seek(self, ns): self.sought(self.engine.seek(ns))
    def sought(self, ns): self.app.mpris.seeked(ns); self.lcd.queue_draw(); self.line.queue_draw()

    # --- commands
    def act_play(self):
        e = self.engine
        if e.want == "playing": e.pause(); self.keep_place()
        elif e.uri and e.want == "paused": e.play()
        elif self.asking: return
        elif len(self.store):
            _, rows = self.tree.get_selection().get_selected_rows()
            self.play_row(rows[0] if rows else Gtk.TreePath(max(0, self.now())))
        else: self.app.act_open()
        self.update()

    def act_stop(self): self.keep_place(); self.stop_asking(); self.engine.stop(); self.screen.levels = [0.0] * BANDS; self.update(); self.screen.queue_draw()
    def act_next(self):
        if not (self.engine is self.disc and self.disc.go_chapter(1)): self.step(1)

    def act_previous(self):
        if self.engine is self.disc and self.disc.go_chapter(-1): return       # on a disc they go from chapter to chapter
        self.seek(0) if self.position() > 3 * SECOND else self.step(-1)

    def choose_title(self, n):
        """Another of the titles on the disc takes the place of the one playing."""
        it = self.row_iter()
        if not it or self.engine is not self.disc: return
        kind, where, _ = disc.parts(self.engine.uri)
        self.store.set_value(it, URI, disc.address(kind, where, n))
        self.play_row(self.store.get_path(it))

    def bookmark_this(self):
        it = self.row_iter()
        if not it: return
        uri = self.store.get_value(it, URI)
        marks = [m for m in read_bookmarks() if m["uri"] != uri] + [{"uri": uri, "title": self.title_text()}]
        write_bookmarks(self, marks); self.app.fill_bookmarks()

    def act_bookmark(self): self.bookmark_this()

    def act_unbookmark(self):
        it = self.row_iter()
        if not it: return
        uri = self.store.get_value(it, URI)
        write_bookmarks(self, [m for m in read_bookmarks() if m["uri"] != uri]); self.app.fill_bookmarks()

    def open_bookmark(self, m):
        rows = [r.path for r in self.store if r[URI] == m["uri"]]
        if not rows:
            self.store.append(["", m["title"], "", "", "", m["uri"], 0.0]); rows = [Gtk.TreePath(len(self.store) - 1)]
            if m["uri"].startswith("file:"): self.teller.ask([m["uri"]])
            self.count_up()
        self.play_row(rows[0])
    def act_skip(self, s): self.seek(self.position() + s * SECOND)
    def act_ahead(self): self.act_skip(10)
    def act_back(self): self.act_skip(-10)
    def act_frame_ahead(self): self.engine.frame(1); self.update()
    def act_frame_back(self): self.engine.frame(-1); self.update()
    def act_louder(self): self.vol.set_value(self.vol.get_value() + .05)
    def act_quieter(self): self.vol.set_value(self.vol.get_value() - .05)
    def act_mute(self, on): self.engine.set_mute(on)
    def act_shuffle(self, on): self.order.shuffle = on; self.order.reset(); self.b_shuffle.show_on(on); conf.set("player", "shuffle", on); self.plan()
    def act_repeat(self, v): self.order.repeat = v; conf.set("player", "repeat", v); self.show_repeat(); self.plan()
    def next_repeat(self): self.activate_action("repeat", GLib.Variant("s", {"none": "all", "all": "one"}.get(self.order.repeat, "none")))
    def show_repeat(self): r = self.order.repeat; self.b_repeat.show_on(r != "none", r == "one"); self.b_repeat.set_tooltip_text({"all": "Repeat All", "one": "Repeat One"}.get(r, "Repeat"))
    def act_speed(self, v): self.engine.set_speed(float(v)); self.app.mpris.changed()
    def act_half(self): self.fit(.5)
    def act_normal(self): self.fit(1)
    def act_double(self): self.fit(2)
    def act_fill(self): self.fit(100)

    def act_visualizer(self, on):
        w, h = self.get_size(); self.arrange()
        if self.film or self.full: return
        if on: self.grown = 170
        self.resize(w, max(300, h + (self.grown if on else -self.grown)))
        if not on: self.grown = 0

    def act_playlist(self, on):
        if not self.film: return
        a, s = self.screen.get_allocation(), self.engine.shape; k = min(a.width / s[0], a.height / s[1]) * self.get_scale_factor() if s else 1
        self.film_list = on; self.arrange()
        if on: self.shown_at = k
        self.fit(k if on else max(k, self.shown_at))

    def act_copy(self):
        """The picture on show, as QuickTime does; for music, the title."""
        c, p = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD), self.engine.picture
        if self.film and p: c.set_image(Gdk.pixbuf_get_from_surface(p, 0, 0, p.get_width(), p.get_height()))
        elif self.uri: c.set_text(" — ".join(x for x in (self.title_text(), self.sub_text()) if x), -1)

    def act_subtitles(self):
        def go(p):
            try: self.engine.open_subtitles(p); conf.set("player", "subtitles", True)
            except (OSError, ValueError): alert(self, "“%s” has no subtitles that Player can read." % os.path.basename(p), "It reads SubRip, SubStation Alpha, WebVTT and MicroDVD files.")
        if self.film: file_dialog(self, title="Open Subtitles", filters=[("Subtitles", tuple("*" + e for e in SUBTITLES)), ("All Files", ("*",))], done=go)


    def toggle_subtitles(self):
        """The S key: off, and back to the ones that were on."""
        n = self.engine.track("text")
        if n >= 0: self.last_read = n; self.app.act_subtitle("-1")
        elif self.film and self.engine.tracks("text"): self.app.act_subtitle(str(getattr(self, "last_read", 0)))

    def talk_menu(self):
        self.b_talk.show_on(False); m = Gtk.Menu.new_from_model(self.app.both_menu()); m.attach_to_widget(self.b_talk, None)
        m.popup_at_widget(self.b_talk, Gdk.Gravity.NORTH_EAST, Gdk.Gravity.SOUTH_EAST, None)

    def act_info(self):
        """Movie Info: what is playing, kept up to date while it shows."""
        if self.info: self.info.present(); return
        w = self.info = Gtk.Window(title="Info", transient_for=self, type_hint=Gdk.WindowTypeHint.UTILITY, resizable=False, destroy_with_parent=True)
        g = Gtk.Grid(column_spacing=10, row_spacing=5, border_width=14); cells = {}
        for n, k in enumerate(("Title", "Artist", "Album", "Source", "Format", "Size", "Frames", "Data Rate", "Time", "Length")):
            a, b = label(k + ":", "aqua-small", x=1, yalign=0), label("", "aqua-small", ellipsize=Pango.EllipsizeMode.MIDDLE, width_chars=34, max_width_chars=34); g.attach(a, 0, n, 1, 1); g.attach(b, 1, n, 1, 1); cells[k] = a, b

        def fill():
            for k, v in self.facts().items():
                a, b = cells[k]; b.get_text() == v or b.set_text(v); a.set_visible(bool(v)); b.set_visible(bool(v))
            return True
        w.add(g); g.show_all(); fill(); t = GLib.timeout_add(500, fill)
        w.connect("destroy", lambda *a: (GLib.source_remove(t), setattr(self, "info", None))); w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True)); w.show()

    def facts(self):
        e, t = self.engine, self.tags; path = Gio.File.new_for_uri(e.uri).get_path() if e.uri else None
        size = "%d × %d pixels" % e.shape if e.video and e.shape else ""
        if size and self.screen.get_allocated_width() > 1: size += " (shown at %d%%)" % round(100 * self.get_scale_factor() * min(self.screen.get_allocated_width() / e.shape[0], self.screen.get_allocated_height() / e.shape[1]))
        rate = t.get("bitrate", 0)
        if path and e.length:
            try: rate = os.path.getsize(path) * 8 * SECOND / e.length
            except OSError: pass
        return {"Title": self.title_text() if e.uri else "Nothing is playing", "Artist": t.get("artist", ""), "Album": t.get("album", ""), "Source": path or webvideo.plain(e.uri or ""), "Format": ", ".join(t[k] for k in ("video-codec", "audio-codec") if t.get(k) and (k != "video-codec" or e.video)),
                "Size": size, "Frames": "%.4g per second" % e.fps if e.video and e.fps else "", "Data Rate": "%d kbit per second" % round(rate / 1000) if rate else "", "Time": clock(e.position()) if e.uri else "", "Length": clock(e.length) if e.length else ""}

    def volumed(self, a):
        self.engine.set_volume(a.get_value())
        if not self.quiet: self.quiet = GLib.timeout_add(800, self.keep_volume)

    def keep_volume(self): self.quiet = 0; conf.set("player", "volume", round(self.vol.get_value(), 2)); self.app.mpris.changed(); return False

    # --- full screen
    def act_full_screen(self): (self.unfullscreen if self.full else self.fullscreen)()

    def stated(self, w, e):
        full = bool(e.new_window_state & Gdk.WindowState.FULLSCREEN)
        if full != self.full:
            self.full = full; self.arrange()
            if not full: self.point(True)
        return False

    def point(self, on):
        g = self.screen.get_window()
        if g: g.set_cursor(None if on else Gdk.Cursor.new_from_name(self.get_display(), "none"))

    def wake(self):
        """In full screen the controller and the pointer show while the mouse moves, and for a moment after."""
        if not self.full: return
        self.hud.set_reveal_child(True); self.point(True)
        if self.resting: GLib.source_remove(self.resting)
        self.resting = GLib.timeout_add(2500, self.rest)

    def rest(self):
        if self.full and (self.want != "playing" or self.line.drag is not None or self.lcd.drag is not None): return True
        self.resting = 0
        if self.full: self.hud.set_reveal_child(False); self.point(False)
        return False

    # --- pointer and keys
    def clicked(self, w, e):
        if e.button == 1 and e.type == Gdk.EventType._2BUTTON_PRESS: self.act_full_screen()
        elif e.button == 3 and e.type == Gdk.EventType.BUTTON_PRESS:
            popup(self, [("Pause" if self.want == "playing" else "Play", "win.play"), ("Next", "win.next"), ("Previous", "win.previous"), None, ("Leave Full Screen" if self.full else "Full Screen", "win.full-screen"), *([("Playlist", "win.playlist")] if self.film and not self.full else []), None, ("Add Bookmark", "win.bookmark"), ("Language", self.app.languages), ("Subtitles", self.app.subtitles), None, ("Show Info", "win.info")], e)
        return True

    def wheel(self, w, e):
        ok, d = e.get_scroll_direction()
        if ok and d in (Gdk.ScrollDirection.UP, Gdk.ScrollDirection.DOWN): (self.act_louder if d == Gdk.ScrollDirection.UP else self.act_quieter)()
        return True

    def key(self, w, e):
        M = Gdk.ModifierType
        if e.state & (M.CONTROL_MASK | M.MOD1_MASK | M.MOD4_MASK): return False
        far, K = bool(e.state & M.SHIFT_MASK), Gdk.keyval_name(Gdk.keyval_to_lower(e.keyval))
        still = self.film and self.want == "paused"
        f = {"space": self.act_play, "f": self.act_full_screen, "m": lambda: self.activate_action("mute", None), "s": self.toggle_subtitles, "Delete": self.act_remove,
             "Right": self.act_frame_ahead if still and not far else lambda: self.act_skip(60 if far else 10), "Left": self.act_frame_back if still and not far else lambda: self.act_skip(-60 if far else -10)}.get(K)
        if self.film and not self.film_list: f = f or {"Up": self.act_louder, "Down": self.act_quieter, "Return": self.act_play, "Home": lambda: self.seek(0)}.get(K)
        if K == "Escape" and self.full: f = self.act_full_screen
        if K in ("Up", "Down", "Return", "Home") and f is None: return False
        if f: f(); self.wake()
        return bool(f)

    def act_remove(self):
        _, rows = self.tree.get_selection().get_selected_rows()
        for p in reversed(rows): self.store.remove(self.store.get_iter(p))
        self.count_up(); self.update()

    def act_clear(self): self.act_stop(); self.store.clear(); self.engine.uri = None; self.set_cover(None); self.set_film(False); self.retitle(); self.count_up(); self.update()

    def act_save_list(self):
        def go(p):
            if not p.lower().endswith((".m3u", ".m3u8")): p += ".m3u8"
            base = os.path.dirname(p)
            try:
                with open(p, "w", encoding="utf-8") as f:
                    f.write("#EXTM3U\n")
                    for r in self.store:
                        q = Gio.File.new_for_uri(r[URI]).get_path()
                        f.write("#EXTINF:%d,%s\n%s\n" % (r[NS] // SECOND or -1, " - ".join(x for x in (r[ARTIST], r[TITLE]) if x), os.path.relpath(q, base) if q and q.startswith(base + "/") else q or r[URI]))
            except OSError as e: alert(self, "The playlist could not be saved.", e.strerror)
        file_dialog(self, save=True, name="Playlist.m3u8", done=go)

    def listmenu(self, w, e):
        if e.button != 3: return False
        r = w.get_path_at_pos(int(e.x), int(e.y))
        if r and not w.get_selection().path_is_selected(r[0]): w.set_cursor(r[0], None, False)
        popup(self, [("Add to Bookmarks", "win.bookmark"), None, ("Remove from Playlist", "win.remove"), ("Clear Playlist", "win.clear"), None, ("Save Playlist…", "win.save-list")], e)
        return True

    # --- keeping things in step
    def tick(self):
        (self.line if self.film else self.lcd).tick()
        if GLib.get_monotonic_time() - self.saved_at > 5000000: self.keep_place()      # in case the program is not closed properly
        return True

    def keep_place(self):
        """Note how far into this video you are, if Player is to remember that."""
        e = self.engine; self.saved_at = GLib.get_monotonic_time()
        if not conf.get("player", "remember", False) or e.want == "stopped" or not (e.video and e.length): return
        at = self.position()
        set_place(e.uri, at if 10 * SECOND < at < e.length - 30 * SECOND else 0)      # nothing to come back to at either end

    def update(self):
        on, some, e = self.want == "playing", len(self.store) > 0, self.engine
        for b in self.plays: b.im.set_from_icon_name("media-playback-pause" if on else "media-playback-start", Gtk.IconSize.DIALOG); b.im.set_pixel_size(b.size); b.set_tooltip_text("Pause" if on else "Play")
        for b in self.steps: b.set_sensitive(some)
        for n in ("next", "previous", "stop", "save-list", "clear"): self.enable(n, some)
        for n in ("ahead", "back"): self.enable(n, self.want != "stopped")
        for n in ("half", "normal", "double", "fill", "subtitles", "frame-ahead", "frame-back"): self.enable(n, self.film)
        for n in ("copy", "info", "bookmark", "unbookmark"): self.enable(n, bool(self.uri))
        it = self.row_iter()
        if it:
            icon = PLAYING if on else PAUSED
            if self.store.get_value(it, ICON) != icon: self.store.set_value(it, ICON, icon)
        if on and not self.timer: self.timer = GLib.timeout_add(200, self.tick)
        elif not on and self.timer: GLib.source_remove(self.timer); self.timer = 0
        if on and e.video and not self.inhibit: self.inhibit = self.app.inhibit(self, Gtk.ApplicationInhibitFlags.IDLE, "Playing a movie")
        elif self.inhibit and not (on and e.video): self.app.uninhibit(self.inhibit); self.inhibit = 0
        self.app.fill_streams()
        self.plan(); self.lcd.queue_draw(); self.line.queue_draw(); self.app.mpris.changed()

    def gone(self, *a):
        self.end_scan(True); self.keep_place()
        for t in (self.timer, self.resting, self.quiet, self.screen.timer, getattr(self, "counting", 0)):
            if t: GLib.source_remove(t)
        if self.quiet: conf.set("player", "volume", round(self.vol.get_value(), 2))
        self.stop_asking(); self.teller.close(); self.gst.close(); self.disc.close()
        if self.inhibit: self.app.uninhibit(self.inhibit)
        self.app.mpris.changed()


def disc_name(uri):
    kind, where, title = disc.parts(uri)
    name = next((n for n, u in disc.found() if disc.parts(u)[:2] == (kind, where)), None)
    if not name: name = "Blu-ray Disc" if kind == disc.BLURAY else "DVD" if where.startswith("/dev/") else os.path.splitext(os.path.basename(where.rstrip("/")))[0]
    return name if title is None else "%s, title %d" % (name, title + 1)


def as_disc(path):
    """A disc's folder, its VIDEO_TS or BDMV folder, or an image of one, becomes the address of a disc."""
    if "://" in path: return path
    if os.path.basename(path.rstrip("/")).upper() in ("VIDEO_TS", "BDMV"): path = os.path.dirname(path.rstrip("/"))
    kind = disc.kind_of(path) if os.path.isdir(path) else disc.image_kind(path) if disc.is_image(path) else None
    return disc.address(kind, path) if kind else path


def bookmarks_file(): return os.path.join(os.path.dirname(config_path()), "player-bookmarks.json")


def places_file(): return os.path.join(os.path.dirname(config_path()), "player-places.json")


def read_places():
    try:
        with open(places_file(), encoding="utf-8") as f: rows = json.load(f)
        return {u: at for u, at in rows.items() if isinstance(at, int)}
    except (OSError, ValueError, AttributeError): return {}


def set_place(uri, at):
    """Remember where a video was left, or with 0 forget it. The 200 used last are kept."""
    places = read_places()
    if not uri or (places.pop(uri, None) is None and not at): return
    if at: places[uri] = int(at)
    p = places_file()
    try:
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".new", "w", encoding="utf-8") as f: json.dump(dict(list(places.items())[-200:]), f, indent=1)
        os.replace(p + ".new", p)
    except OSError: pass                                            # not worth stopping a film for


def forget_places():
    try: os.remove(places_file())
    except OSError: pass


def read_bookmarks():
    try:
        with open(bookmarks_file(), encoding="utf-8") as f: rows = json.load(f)
        return [m for m in rows if isinstance(m, dict) and isinstance(m.get("uri"), str) and isinstance(m.get("title"), str)]
    except (OSError, ValueError, TypeError): return []


def write_bookmarks(win, marks):
    p = bookmarks_file()
    try:
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p + ".new", "w", encoding="utf-8") as f: json.dump(marks, f, indent=1)
        os.replace(p + ".new", p)
    except OSError as e: alert(win, "The bookmark could not be saved.", e.strerror)


class Player(DocApp):
    ident, name, icon, blurb = "org.cheetah.Player", "Player", "cheetah-player", "Plays music and movies."
    help_topic, has_preferences, prefs = "apps", True, None
    filters = (("Music and Movies", tuple("*" + e for e in AUDIO + VIDEO + LISTS + (".iso",))),)
    states = {"language": "", "subtitle": "-1"}

    def __init__(self):
        super().__init__()
        self.languages, self.subtitles, self.titles, self.marks, self.shown = Gio.Menu(), Gio.Menu(), Gio.Menu(), Gio.Menu(), None

    def do_startup(self):
        self.mpris = Mpris(self); DocApp.do_startup(self)
        for name, fn in (("open-bookmark", self.go_bookmark), ("disc-title", self.go_title)):
            a = Gio.SimpleAction.new(name, GLib.VariantType("s")); a.connect("activate", lambda a, v, fn=fn: fn(int(v.get_string()))); self.add_action(a)
        self.fill_streams(); self.fill_bookmarks()

    def fill_bookmarks(self):
        rows = [(m["title"].replace("_", "__"), "app.open-bookmark::%d" % i) for i, m in enumerate(read_bookmarks())]
        fill_menu(self.marks, [("Add Bookmark", "win.bookmark"), ("Remove Bookmark", "win.unbookmark"), None, *(rows or [("No Bookmarks Yet", NONE)])])

    def go_bookmark(self, i):
        marks = read_bookmarks()
        if i < len(marks):
            self.new_window(); self.player().open_bookmark(marks[i])

    def go_title(self, n):
        if self.player(): self.player().choose_title(n)

    def act_preferences(self):
        if self.prefs: self.prefs.present(); return
        w = self.prefs = Gtk.Window(title="Player Preferences", resizable=False, type_hint=Gdk.WindowTypeHint.DIALOG)
        if self.player(): w.set_transient_for(self.player())
        check = Gtk.CheckButton(label="Remember your place in videos", active=bool(conf.get("player", "remember", False)))

        def chosen(c):
            conf.set("player", "remember", c.get_active())
            if not c.get_active(): forget_places()
        check.connect("toggled", chosen)
        box = vbox(check, label("A video you open again goes on from where you left it.\nTurning this off forgets the places kept so far.", "aqua-small"), spacing=6); box.set_border_width(18)
        w.add(box); self.add_window(w)
        w.connect("destroy", lambda *a: setattr(self, "prefs", None)); w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True))
        w.show_all()

    def act_disc(self):
        """Play the film on the disc in the computer."""
        have = disc.found()
        if have: self.open_files([u for _, u in have])
        else: self.new_window(); alert(self.player(), "There is no DVD or Blu-ray disc with a film in the computer.", "A copy of one on the disk can be opened with Open…: an .iso file, or drop its folder on the window.")

    def do_shutdown(self):
        """However the program ends, playing stops first: the sound and picture run in threads of their own."""
        for w in self.get_windows(): w.destroy()
        DocApp.do_shutdown(self)

    def menus(self):
        return [("File", [("Open…", "app.open", "<Primary>o"), ("Open Location…", "app.location", "<Primary>u"), ("Open Video Page…", "app.video-page", "<Primary><Shift>u"), ("Play Disc", "app.disc", "<Primary><Shift>o"), ("Open Recent", self.recents), None, ("Save Playlist…", "win.save-list", "<Primary>s"), ("Show Info", "win.info", "<Primary>i"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Copy", "win.copy", "<Primary>c"), ("Select All", "win.select-all", "<Primary>a"), None, ("Remove from Playlist", "win.remove"), ("Clear Playlist", "win.clear")]),
                ("Controls", [("Play or Pause", "win.play", "<Primary>p"), ("Stop", "win.stop", "<Primary>period"), ("Next", "win.next", "<Primary>Right"), ("Previous", "win.previous", "<Primary>Left"), None, ("Ahead 10 Seconds", "win.ahead"), ("Back 10 Seconds", "win.back"), ("Next Frame", "win.frame-ahead"), ("Previous Frame", "win.frame-back"), ("Disc Title", self.titles),
                              ("Speed", [("Half", "win.speed::0.5"), ("Three Quarters", "win.speed::0.75"), ("Normal", "win.speed::1.0"), ("One and a Quarter", "win.speed::1.25"), ("One and a Half", "win.speed::1.5"), ("Double", "win.speed::2.0")]), None,
                              ("Shuffle", "win.shuffle"), ("Repeat", [("Off", "win.repeat::none"), ("All", "win.repeat::all"), ("One", "win.repeat::one")]), None, ("Louder", "win.louder", "<Primary>Up"), ("Quieter", "win.quieter", "<Primary>Down"), ("Mute", "win.mute", "<Primary><Alt>Down")]),
                ("Language", self.languages), ("Subtitles", self.subtitles), ("Bookmarks", self.marks),
                ("View", [("Half Size", "win.half", "<Primary>0"), ("Normal Size", "win.normal", "<Primary>1"), ("Double Size", "win.double", "<Primary>2"), ("Fill Screen", "win.fill", "<Primary>3"), ("Full Screen", "win.full-screen", "<Primary>f"), None, ("Playlist", "win.playlist", "<Primary>l"), ("Visualizer", "win.visualizer", "<Primary>t")]), WINDOW, HELP]

    def fill_streams(self):
        """The menus Language and Subtitles, for the movie that is playing."""
        w = self.player(); e = w.engine if w else None; film = bool(e and (e.video or w.film))
        voices, texts = (e.tracks("audio"), e.tracks("text")) if film else ([], [])
        titles = w.disc.titles() if w and e is w.disc else []
        if self.shown != (film, voices, texts, titles):
            self.shown = film, voices, texts, titles
            fill_menu(self.titles, [(t.replace("_", "__"), "app.disc-title::%d" % n) for n, t in enumerate(titles)] or [("No Disc is Playing", NONE)])
            fill_menu(self.languages, [(n, "app.language::%d" % i) for i, n in enumerate(voices)] or [("No Languages to Choose", NONE)])
            fill_menu(self.subtitles, ([("Off", "app.subtitle::-1")] + [(n, "app.subtitle::%d" % i) for i, n in enumerate(texts)] if texts else [("No Subtitles in This Movie" if film else "No Subtitles", NONE)]) + [None, ("Open Subtitles…", "win.subtitles")])
        for name, kind in (("language", "audio"), ("subtitle", "text")): self.lookup_action(name).set_state(GLib.Variant("s", str(e.track(kind) if film else -1)))

    def both_menu(self):
        """Languages and subtitles in one menu, for the button under the movie."""
        m = Gio.Menu(); m.append_section("Language", self.languages); m.append_section("Subtitles", self.subtitles); return m

    def act_language(self, v): self.pick("audio", v)
    def act_subtitle(self, v): conf.set("player", "subtitles", v != "-1"); self.pick("text", v)

    def pick(self, kind, v):
        w = self.player()
        if w: w.engine.pick_track(kind, int(v)); self.fill_streams()

    def player(self): return next((w for w in self.get_windows() if isinstance(w, PlayerWindow)), None)
    def new_window(self): (self.player() or PlayerWindow(self)).present()

    def open_files(self, paths, options=()):
        w = self.player() or PlayerWindow(self); w.present()
        w.append(paths, play="--enqueue" not in options or not w.uri)

    def act_location(self):
        def go(t): self.open_files([t if "://" in t else "https://" + t])
        self.ask_address("Open Location", "The address of a music or video file on the web, such as https://example.com/video.mp4, or of a stream.", go)

    def act_video_page(self):
        def go(t):
            p = webvideo.page(t)
            if p: self.open_files([p])
            else: alert(self.player(), "“%s” is not the address of a web page." % t)
        self.ask_address("Open Video Page", "The address of a page with a video or a list of them, on YouTube and many other sites. Player finds the video with yt-dlp.", go)

    def ask_address(self, title, detail, go):
        """Ask for an address. One that was copied just before is filled in already."""
        e = ask_text(self.player(), title, "https://", "Open", lambda t: t.strip() not in ("", "https://") and go(t.strip()), detail=detail); e.set_width_chars(46)

        def got(c, t):
            t = (t or "").strip()
            if t.startswith(("http://", "https://")) and len(t.split()) == 1 and e.get_realized() and e.get_text() == "https://": e.set_text(t); e.select_region(0, -1)
        Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).request_text(got)


def main(): run(Player())


if __name__ == "__main__": main()
