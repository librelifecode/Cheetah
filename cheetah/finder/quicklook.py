"""Quick Look: press Space on a file to see what is in it without opening a program.

The panel never takes the keyboard from the Finder window it belongs to, so the arrow
keys go on choosing files there and the panel follows. Only in full screen does it
have the keyboard itself; it then hands on the keys it has no use for."""
import html
import os
import re
import shutil
import tempfile
import threading
import zipfile

import cairo

from ..ui import Gdk, Gio, GLib, Gtk, Pango, css, hbox, human_size, label, rounded, run_async, scrolled, see_through, vbox
from . import images, ops
from .model import file_for, scheme

MARGIN, TITLE, EDGE = 14, 28, 8                                     # shadow, title bar, and the dark rim around the content
TEXT_LIMIT = 400000
OFFICE = ("application/vnd.oasis.opendocument.", "application/vnd.openxmlformats-officedocument.", "application/msword", "application/vnd.ms-excel", "application/vnd.ms-powerpoint", "application/rtf", "text/rtf")
TEXTS = ("application/json", "application/xml", "application/javascript", "application/x-shellscript", "application/x-yaml", "application/yaml", "application/toml", "application/sql", "application/x-desktop", "application/x-perl", "application/x-ruby", "application/x-php")
ARROWS = {Gdk.KEY_Left: -1, Gdk.KEY_Right: 1, Gdk.KEY_KP_Left: -1, Gdk.KEY_KP_Right: 1}
CSS = """
.quicklook, .quicklook label { color: #f2f2f4; text-shadow: none; }
.quicklook .dim-label { color: #b4b6bc; }
.quicklook button:not(.hud) label { color: #111; }
.quicklook .hud { min-height: 18px; min-width: 16px; padding: 0 7px; margin: 0; color: #f2f2f4; text-shadow: none; box-shadow: none; border: 1px solid rgba(255,255,255,.28); border-radius: 10px;
  background-color: rgba(255,255,255,.10); background-image: none; }
.quicklook .hud label { font-size: 8.5pt; }
.quicklook .hud:hover { background-color: rgba(255,255,255,.24); }
.quicklook .hud:active { background-color: rgba(255,255,255,.42); }
.quicklook .hud:disabled, .quicklook .hud:disabled label { color: rgba(255,255,255,.35); }
.quicklook textview, .quicklook textview text { background-color: #fff; color: #111; }
.quicklook textview.code { font-family: Monaco, "DejaVu Sans Mono", monospace; font-size: 9pt; }
"""


def local_path(i):
    """Where the contents can be read, also for things in the Trash."""
    return i.path or (file_for(i.target).get_path() if i.info else None)


def is_text(path):
    """Whether a file of no known kind can be read as text."""
    try:
        with open(path, "rb") as f: b = f.read(4096)
    except OSError: return False
    if not b or b"\0" in b: return False
    try: b.decode("utf-8")
    except UnicodeDecodeError as e: return e.start > len(b) - 4        # only the last letter is cut in half
    return True


def kind_of(i):
    """How an item is shown: folder, picture, pdf, media, archive, office, text or other."""
    from .. import media, pictures
    if i.app or i.volume or i.mount: return "other"
    if i.is_dir: return "folder"
    p, c = local_path(i), i.ctype or ""
    if not p or i.broken: return "other"
    if c == "application/pdf": return "pdf"
    if c in pictures.readable_types() or c.startswith("image/svg"): return "picture"
    if c.startswith(("audio/", "video/")) and not p.lower().endswith(media.LISTS) or p.lower().endswith(media.AUDIO + media.VIDEO) and not Gio.content_type_is_a(c, "text/plain"): return "media"
    if c in ops.ARCHIVES: return "archive"
    if c.startswith(OFFICE): return "office"
    if Gio.content_type_is_a(c, "text/plain") or c in TEXTS or c in ("", "application/octet-stream") and is_text(p): return "text"
    return "other"


def libreoffice():
    """LibreOffice's command, if it is installed. Apache OpenOffice has one of the same name, but opens windows when asked to convert."""
    found = (GLib.find_program_in_path(n) for n in ("libreoffice", "soffice"))
    return next((p for p in found if p and "libreoffice" in os.path.realpath(p).lower()), None)


def office_text(path):
    """The words in an OpenDocument or Office Open XML file, one paragraph a line. Empty if there is no getting at them."""
    try:
        with zipfile.ZipFile(path) as z:
            names = [n for n in z.namelist() if n in ("content.xml", "word/document.xml") or re.fullmatch(r"ppt/slides/slide\d+\.xml", n)]
            names.sort(key=lambda n: [int(d) for d in re.findall(r"\d+", n)])
            if sum(z.getinfo(n).file_size for n in names) > 60 << 20: return ""
            xml = "\n".join(z.read(n).decode("utf-8", "replace") for n in names)
    except (OSError, zipfile.BadZipFile, KeyError, RuntimeError): return ""
    xml = re.sub(r"<office:(automatic-styles|font-face-decls|scripts)\b.*?</office:\1>", "", xml, flags=re.S)
    xml = re.sub(r"</(text:p|text:h|w:p|a:p)>|<(text:line-break|w:br)/>", "\n", xml); xml = re.sub(r"<(text:tab|w:tab)/>|</table:table-cell>", "\t", xml)
    return re.sub(r"\n{3,}", "\n\n", html.unescape(re.sub(r"<[^>]+>", "", xml))).strip()[:TEXT_LIMIT]


def fitted(size, room, smallest=(300, 200)):
    """The size for something with a shape of its own: never enlarged, never larger than the room there is."""
    k = min(1, room[0] / size[0], room[1] / size[1])
    return max(smallest[0], round(size[0] * k)), max(smallest[1], round(size[1] * k))


class Paper(Gtk.DrawingArea):
    """A picture or a PDF document, drawn by the classes Preview uses."""

    def __init__(self, doc):
        super().__init__(hexpand=True, vexpand=True)
        self.doc, self.pdf, self.timer = doc, hasattr(doc, "sizes"), 0
        self.connect("draw", self.draw)
        if self.pdf: self.connect("size-allocate", self.sized)
        elif doc.anim: self.timer = GLib.timeout_add(max(20, doc.it.get_delay_time()), self.frame); self.connect("destroy", lambda *a: self.timer and GLib.source_remove(self.timer))

    def zoom(self):
        W, H = self.get_allocated_width(), self.get_allocated_height()
        return (W - 24) / self.doc.width if self.pdf else min(1 if not self.doc.svg else 8, W / self.doc.size[0], H / self.doc.size[1])

    def sized(self, w, a):
        h = int(self.doc.size[1] * (a.width - 24) / self.doc.width) + 24
        if h != self.get_size_request()[1]: GLib.idle_add(lambda: self.set_size_request(-1, h) and False)

    def draw(self, w, cr):
        z = self.zoom(); s = self.doc.size
        if self.pdf: cr.set_source_rgb(.36, .37, .39); cr.paint(); cr.translate(12, 12)
        else:
            cr.translate(round((self.get_allocated_width() - s[0] * z) / 2), round((self.get_allocated_height() - s[1] * z) / 2))
            if self.doc.pb.get_has_alpha():                          # a transparent picture lies on a light ground
                cr.rectangle(0, 0, s[0] * z, s[1] * z); cr.set_source_rgb(.93, .93, .94); cr.fill()
        self.doc.paint(cr, 1, z, self.queue_draw)
        return True

    def frame(self):
        self.doc.it.advance(None); self.doc.pb = self.doc.it.get_pixbuf(); self.queue_draw()
        self.timer = GLib.timeout_add(max(20, self.doc.it.get_delay_time()), self.frame)
        return False


class Film(Gtk.Box):
    """A song or a movie with its controls. It starts by itself and stops with the panel."""

    def __init__(self, panel, item, path):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        from ..apps import player
        from ..media import Engine
        self.panel, self.item, self.shaped = panel, item, False
        self.engine = Engine(self.told)
        self.screen = player.Screen(self); self.screen.set_no_show_all(True)
        self.pic = Gtk.Image(vexpand=True); self.pic.set_from_surface(images.icon_surface(item.icon, 128, self.get_scale_factor()))
        self.name = label(item.name, "aqua-strong", x=.5, ellipsize=Pango.EllipsizeMode.MIDDLE); self.sub = label("", "aqua-small", "dim-label", x=.5, ellipsize=Pango.EllipsizeMode.END)
        self.song = vbox(self.name, self.sub, spacing=3)
        self.b = hud("❚❚", self.toggle, "Pause"); self.b.set_size_request(34, -1); self.b.set_valign(Gtk.Align.CENTER)
        self.line = player.Timeline(self)
        row = hbox(self.b, (self.line,), spacing=2); row.set_margin_start(6)
        for w, grow in ((self.screen, True), (self.pic, True), (self.song, False), (row, False)): self.pack_start(w, grow, grow, 0)
        self.timer = GLib.timeout_add(200, lambda: self.line.tick() or True)
        self.connect("destroy", self.gone)
        self.engine.load(GLib.filename_to_uri(path))

    # what Screen and Timeline ask of whoever holds them
    def position(self): return self.engine.position()
    def sought(self, ns): pass
    def keep_shape(self): return False

    def toggle(self):
        e = self.engine
        if e.want == "playing": e.pause()
        elif e.want == "stopped": e.load(e.uri)
        else:
            if e.length and e.position() >= e.length - 1e8: e.seek(0)
            e.play()
        self.label_button()

    def label_button(self): on = self.engine.want == "playing"; self.b.set_label("❚❚" if on else "▶"); self.b.set_tooltip_text("Pause" if on else "Play")

    def told(self, what, *a):
        e = self.engine
        if what == "frame" and e.video: self.screen.queue_draw()
        elif what in ("shape", "measured"):
            if e.video and e.shape and not self.shaped:
                self.shaped = True
                self.pic.hide(); self.song.hide(); self.screen.show()
                w, h = fitted(e.shape, self.panel.room(), (360, 200)); self.panel.fit(w, h + 32)
            self.line.queue_draw()
        elif what == "tags":
            self.name.set_text(e.tags.get("title") or self.item.name); self.sub.set_text(" — ".join(e.tags[k] for k in ("artist", "album") if e.tags.get(k)))
        elif what == "cover": self.cover(a[0])
        elif what == "ended": e.pause(); self.label_button()
        elif what == "error": self.panel.plain(self.item, "It cannot be played here: " + a[0])

    def cover(self, data):
        from ..ui import GdkPixbuf
        try: l = GdkPixbuf.PixbufLoader(); l.write(data); l.close(); pb = l.get_pixbuf()
        except GLib.Error: return
        k = 190 * self.get_scale_factor() / max(pb.get_width(), pb.get_height())
        small = pb.scale_simple(max(1, round(pb.get_width() * k)), max(1, round(pb.get_height() * k)), GdkPixbuf.InterpType.BILINEAR)
        self.pic.set_from_surface(Gdk.cairo_surface_create_from_pixbuf(small, self.get_scale_factor(), None))

    def gone(self, *a):
        if self.timer: GLib.source_remove(self.timer); self.timer = 0; self.engine.close()


def hud(text, fn, tip=None):
    b = Gtk.Button(label=text, can_focus=False, tooltip_text=tip, valign=Gtk.Align.CENTER)
    b.get_style_context().add_class("hud"); b.connect("clicked", lambda w: fn())
    return b


class QuickLook(Gtk.Window):
    _css = None

    def __init__(self, app):
        super().__init__(title="Quick Look", decorated=False, type_hint=Gdk.WindowTypeHint.UTILITY, skip_taskbar_hint=True, skip_pager_hint=True)
        if not QuickLook._css: QuickLook._css = css(CSS)
        self.app, self.host, self.items, self.at, self.token, self.timer, self.full, self.tmp, self.job = app, None, [], 0, 0, 0, False, None, None
        self.uri, self.body, self.want, self.middle, self.moved = None, None, (420, 260), None, False
        self.set_accept_focus(False)
        self.get_style_context().add_class("quicklook")
        see_through(self, self.glass)
        self.x = hud("✕", self.close_panel, "Close")
        self.prev, self.next = hud("◀", lambda: self.step(-1), "Previous"), hud("▶", lambda: self.step(1), "Next")
        self.name = label("", "aqua-strong", x=.5, ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.open_btn, self.full_btn = hud("Open", self.open_item), hud("⤢", self.toggle_full, "Full screen")
        bar = hbox(self.x, self.prev, self.next, (self.name,), self.open_btn, self.full_btn, spacing=5)
        bar.set_size_request(-1, TITLE); bar.set_margin_start(8); bar.set_margin_end(8)
        self.bar = Gtk.EventBox(visible_window=False, above_child=False); self.bar.add(bar)
        self.bar.connect("button-press-event", self.pressed)
        self.holder = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.grip = Gtk.DrawingArea(halign=Gtk.Align.END, valign=Gtk.Align.END); self.grip.set_size_request(13, 13); self.grip.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.grip.connect("draw", self.draw_grip)
        self.grip.connect("button-press-event", lambda w, e: setattr(self, "moved", True) or self.begin_resize_drag(Gdk.WindowEdge.SOUTH_EAST, 1, int(e.x_root), int(e.y_root), e.time) or True)
        over = Gtk.Overlay(); over.add(vbox(self.bar, (self.holder,), spacing=0)); over.add_overlay(self.grip)
        self.frame = over
        self.add(over); self.margins()
        self.connect("delete-event", lambda *a: self.close_panel() or True); self.connect("key-press-event", lambda w, e: self.key(e))
        self.connect("window-state-event", self.state)

    # --- the frame
    def margins(self):
        m = 0 if self.full else MARGIN
        for n in ("start", "end", "top", "bottom"): getattr(self.frame, "set_margin_" + n)(m)
        for n in ("start", "end", "bottom"): getattr(self.holder, "set_margin_" + n)(0 if self.full else EDGE)
        self.grip.set_visible(not self.full)

    def glass(self, w, cr):
        W, H = w.get_allocated_width(), w.get_allocated_height()
        cr.set_operator(cairo.OPERATOR_SOURCE)
        if self.full: cr.set_source_rgb(.05, .05, .06); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER); return False
        cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        m = MARGIN
        for k in range(10): rounded(cr, m - k, m + 3 - k, W - 2 * m + 2 * k, H - 2 * m + 2 * k, 8 + k); cr.set_source_rgba(0, 0, 0, .035); cr.fill()
        rounded(cr, m + .5, m + .5, W - 2 * m - 1, H - 2 * m - 1, 8)
        g = cairo.LinearGradient(0, m, 0, m + TITLE); g.add_color_stop_rgba(0, .30, .31, .33, .92); g.add_color_stop_rgba(1, .13, .13, .145, .92)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgba(1, 1, 1, .28); cr.set_line_width(1); cr.stroke()
        return False

    def draw_grip(self, w, cr):
        cr.set_source_rgba(1, 1, 1, .45); cr.set_line_width(1)
        for k in (3, 6, 9): cr.move_to(11.5, k + .5); cr.line_to(k + .5, 11.5); cr.stroke()

    def pressed(self, w, e):
        if e.button != 1: return False
        if e.type == Gdk.EventType._2BUTTON_PRESS: self.toggle_full()
        elif e.type == Gdk.EventType.BUTTON_PRESS and not self.full: self.moved = True; self.begin_move_drag(1, int(e.x_root), int(e.y_root), e.time)
        return True

    def area(self):
        """The part of the screen the panel may use."""
        d, w = Gdk.Display.get_default(), self if self.get_visible() else self.host
        m = d.get_monitor_at_window(w.get_window()) if w and w.get_window() and not getattr(w, "is_desktop", False) else d.get_primary_monitor() or d.get_monitor(0)
        return m.get_workarea()

    def room(self): a = self.area(); return int(a.width * .8), int(a.height * .86) - TITLE - EDGE

    def fit(self, w, h):
        """Give the content w by h, keeping the middle of the panel where it is."""
        self.want = w, h
        if self.full: return
        a = self.area(); w, h = min(int(w) + 2 * (EDGE + MARGIN), a.width), min(int(h) + TITLE + EDGE + 2 * MARGIN, a.height)
        if self.moved: (x, y), (ow, oh) = self.get_position(), self.get_size(); self.middle, self.moved = (x + ow / 2, y + oh / 2), False
        cx, cy = self.middle or (a.x + a.width / 2, a.y + a.height / 2)
        self.resize(w, h)
        self.move(int(max(a.x, min(cx - w / 2, a.x + a.width - w))), int(max(a.y, min(cy - h / 2, a.y + a.height - h))))

    def toggle_full(self):
        if self.full: self.unfullscreen()
        else:
            self.set_accept_focus(True); self.fullscreen(); self.present_with_time(Gtk.get_current_event_time())

    def state(self, w, e):
        full = bool(e.new_window_state & Gdk.WindowState.FULLSCREEN)
        if full == self.full: return False
        self.full = full; self.margins(); self.queue_draw()
        if not full:
            self.set_accept_focus(False)
            if self.host and self.get_visible(): self.host.present_with_time(Gtk.get_current_event_time()); GLib.idle_add(lambda: self.fit(*self.want) and False)
        return False

    # --- opening and closing
    def toggle(self, host):
        if self.get_visible(): self.close_panel()
        else: self.look_at(host, host.items())

    def look_at(self, host, items):
        if not items: return
        if self.host is not host:
            self.host = host; self.set_transient_for(None if host.is_desktop else host); self.set_keep_above(host.is_desktop)
        self.items, self.at, self.uri = items, 0, None
        first = not self.get_visible()
        self.show_item(0 if first else 70)                            # holding an arrow key down passes over files without reading them all
        if first: self.middle, self.moved = None, False; self.show_all(); self.grip.set_visible(not self.full); self.fit(*self.want)      # window managers like to choose the place themselves

    def follow(self, host):
        """The selection has changed."""
        if not self.get_visible(): return
        items = host.items()
        if items and [i.uri for i in items] != [i.uri for i in self.items]: self.look_at(host, items)

    def close_panel(self):
        self.drop()
        self.hide()
        if self.full: self.unfullscreen(); self.full = False; self.margins(); self.set_accept_focus(False)
        if self.tmp: shutil.rmtree(self.tmp, ignore_errors=True); self.tmp = None
        self.host, self.items, self.uri = None, [], None

    def host_gone(self, host):
        if self.host is host: self.close_panel()

    def step(self, by):
        if len(self.items) > 1: self.at = (self.at + by) % len(self.items); self.uri = None; self.show_item(0)

    def open_item(self):
        host, i = self.host, self.items[self.at]
        self.close_panel(); host.open_items([i])

    def key(self, e):
        """True if the key was meant for the panel."""
        if not self.get_visible() or e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK | Gdk.ModifierType.SUPER_MASK): return False
        k = e.keyval
        if k == Gdk.KEY_space or k == Gdk.KEY_Escape and not self.full: self.close_panel(); return True
        if k == Gdk.KEY_Escape: self.toggle_full(); return True
        if k in ARROWS and len(self.items) > 1: self.step(ARROWS[k]); return True
        if self.full and self.host:
            if k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter): self.open_item(); return True
            f = self.host.get_focus()
            if f and k in (*ARROWS, Gdk.KEY_Up, Gdk.KEY_Down, Gdk.KEY_Home, Gdk.KEY_End): f.event(e)
            return True
        return False

    # --- the contents
    def drop(self):
        """Forget what is shown, and stop whatever is still being made ready."""
        self.token += 1
        if self.timer: GLib.source_remove(self.timer); self.timer = 0
        if self.job: self.job.force_exit(); self.job = None
        if self.body: self.body.destroy(); self.body = None

    def put(self, w, size=None):
        if self.body: self.body.destroy()
        self.body = w
        self.holder.pack_start(w, True, True, 0); w.show_all()
        if size: self.fit(*size)

    def show_item(self, wait):
        i = self.items[self.at]
        if i.uri == self.uri: return
        self.uri = i.uri
        many = len(self.items) > 1
        self.name.set_text(i.name + ("   (%d of %d)" % (self.at + 1, len(self.items)) if many else ""))
        for b in (self.prev, self.next): b.set_no_show_all(not many); b.set_visible(many)
        app = Gio.AppInfo.get_default_for_type(i.ctype, False) if i.ctype and not i.is_dir and not i.app else None
        self.open_btn.set_label("Open with " + app.get_name() if app else "Open")
        self.open_btn.set_sensitive(scheme(i.uri) != "trash")
        self.token += 1
        if self.timer: GLib.source_remove(self.timer)
        if self.job: self.job.force_exit(); self.job = None

        def go():
            self.timer = 0
            what = kind_of(i)
            try: getattr(self, "show_" + what)(i, local_path(i))
            except (OSError, GLib.Error, RuntimeError, ValueError) as e: self.plain(i, getattr(e, "message", None) or str(e))
            return False
        if wait: self.timer = GLib.timeout_add(wait, go)
        else: go()

    def later(self, work, done, i):
        """Do the slow part on a thread; forget the result if another file is shown by then."""
        token = self.token

        def finish(got, err):
            if token != self.token: return False
            if err: self.plain(i, err)
            else: done(got)
            return False

        def run():
            try: got, err = work(), None
            except GLib.Error as e: got, err = None, e.message
            except Exception as e: got, err = None, str(e) or type(e).__name__      # whatever is wrong with the file, say so in the panel
            GLib.idle_add(finish, got, err)
        threading.Thread(target=run, daemon=True).start()

    def plain(self, i, note=None, extra=None):
        """Icon, name, kind, size and date: for whatever cannot be shown itself."""
        pic = Gtk.Image(valign=Gtk.Align.CENTER)

        def paint():
            pb = images.thumbnail(i, 256, paint)
            if pb: pic.set_from_pixbuf(pb)
            else: pic.set_from_surface(images.icon_surface(i.icon, 128, self.get_scale_factor()))
        paint()
        size = label(i.size_text() if i.size >= 0 else "", "aqua-small", "dim-label", x=0)
        rows = [label(i.name, "aqua-strong", x=0, wrap=True, max_width_chars=30), label(i.kind(), "aqua-small", "dim-label", x=0), size]
        rows[0].set_line_wrap_mode(Pango.WrapMode.WORD_CHAR)
        if i.mtime: rows.append(label("Modified: " + i.date_text(), "aqua-small", "dim-label", x=0))
        if note: rows.append(label(note[:300], "aqua-small", x=0, wrap=True, max_width_chars=36))
        if extra: rows.append(extra)
        self.put(hbox(pic, (vbox(*rows, spacing=5, valign=Gtk.Align.CENTER),), spacing=22, margin=20), (470, 250 if not extra else 330))
        return size

    def show_other(self, i, p): self.plain(i, "The original cannot be found." if i.broken else None)

    def show_folder(self, i, p):
        size = self.plain(i)
        if not p: return
        token = self.token

        def walk():
            n = total = 0
            try: top = sum(not x.name.startswith(".") for x in os.scandir(p))
            except OSError: return
            say = lambda more: GLib.idle_add(lambda: token == self.token and size.set_text("%s, %s%s" % (ops.plural(top, "item"), human_size(total), "…" if more else "")) and False)
            say(True)
            for d, dirs, files in os.walk(p):
                for f in files:
                    try: total += os.lstat(os.path.join(d, f)).st_size
                    except OSError: pass
                    n += 1
                    if n % 3000 == 0: say(True)
                if token != self.token: return
            say(False)
        threading.Thread(target=walk, daemon=True).start()

    def show_archive(self, i, p):
        from .peek import archive_peek
        self.plain(i, None, archive_peek(p, 220))

    def show_picture(self, i, p):
        from ..apps import preview
        self.later(lambda: preview.Picture(p), lambda d: self.put(Paper(d), fitted([v * (4 if d.svg and max(d.size) < 200 else 1) for v in d.size], self.room())), i)

    def show_pdf(self, i, p, title=None):
        from ..apps import preview

        def done(d):
            rw, rh = self.room(); w, h = d.sizes[0]
            k = min(1.1, (rh - 24) / h, (rw - 40) / w)
            s = scrolled(Paper(d), Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC if d.pages == 1 else Gtk.PolicyType.ALWAYS)
            self.put(s, (max(360, w * k + 24 + 17), max(240, h * k + 24)))
        self.later(lambda: preview.Pdf(p), done, i)

    def show_office(self, i, p):
        """LibreOffice makes a PDF of it, with a profile of its own so that an open LibreOffice is not disturbed.
        Without it the words alone are shown."""
        exe = libreoffice()
        if not exe: self.later(lambda: office_text(p), lambda t: self.put_text(t, False) if t.strip() else self.plain(i), i); return
        self.tmp = self.tmp or tempfile.mkdtemp(prefix="cheetah-look-")
        out = os.path.join(self.tmp, "%x-%d" % (abs(hash(p)), i.mtime)); pdf = os.path.join(out, os.path.splitext(os.path.basename(p))[0] + ".pdf")
        if os.path.exists(pdf): self.show_pdf(i, pdf); return
        self.plain(i, "Preparing the document…")
        token = self.token

        def done(status, o, err):
            if token != self.token: return
            self.job = None
            if os.path.exists(pdf): self.show_pdf(i, pdf)
            else: self.plain(i)
        self.job = run_async([exe, "-env:UserInstallation=" + GLib.filename_to_uri(os.path.join(self.tmp, "profile")), "--headless", "--norestore", "--convert-to", "pdf", "--outdir", out, p], done)

    def show_media(self, i, p): self.put(Film(self, i, p), (420, 300))

    def show_text(self, i, p):
        from ..apps.textedit import GtkSource, decode

        def read():
            with open(p, "rb") as f: b = f.read(TEXT_LIMIT + 1)
            more = len(b) > TEXT_LIMIT
            if more: b = b[:b.rfind(b"\n", 0, TEXT_LIMIT) + 1 or TEXT_LIMIT]          # not in the middle of a letter
            return decode(b)[0].replace("\0", "\N{REPLACEMENT CHARACTER}"), more

        def done(got):
            lang = GtkSource.LanguageManager.get_default().guess_language(os.path.basename(p), i.ctype or None)
            self.put_text(got[0] + ("\n…" if got[1] else ""), True, lang)
        self.later(read, done, i)

    def put_text(self, text, code, lang=None):
        from ..apps.textedit import GtkSource
        buf = GtkSource.Buffer(); buf.set_style_scheme(GtkSource.StyleSchemeManager.get_default().get_scheme("tango"))
        buf.set_language(lang); buf.set_text(text)
        v = GtkSource.View(buffer=buf, editable=False, cursor_visible=False, left_margin=12, right_margin=12, top_margin=10, bottom_margin=10, tab_width=4,
                           wrap_mode=Gtk.WrapMode.NONE if lang and lang.get_section() != "Markup" else Gtk.WrapMode.WORD_CHAR)
        if code: v.get_style_context().add_class("code")
        rw, rh = self.room()
        self.put(scrolled(v), (min(rw, 640), min(rh, max(220, min(600, (text.count("\n") + len(text) // 90 + 1) * 16 + 40)))))
