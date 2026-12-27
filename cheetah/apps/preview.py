"""Preview: pictures and PDF documents.

PDF pages scroll one after another; their text can be searched, selected and
copied. Pictures can be turned, cropped, resized, adjusted and exported in
another format. The sidebar shows the pages, or the pictures in the folder."""
import bisect
import html
import math
import os
import re
import subprocess
import threading
from collections import OrderedDict

import cairo

from .. import pictures
from ..config import conf                                           # noqa: E402
from ..docapp import DocApp, takes_files                            # noqa: E402
from ..finder.model import files_in, sorting                         # noqa: E402
from ..ui import HELP, WINDOW, Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, Window, alert, button, dark, file_dialog, hbox, human_size, label, popup, run, scrolled, spawn, vbox  # noqa: E402

R = GdkPixbuf.PixbufRotation
GAP = 14                    # between PDF pages, in document pixels
THUMB = 112


def readable(): return pictures.readable_types()


class Picture:
    """One picture, or an animation."""
    pages = 1

    def __init__(self, path):
        self.path, self.anim, self.edits = path, None, 0
        a = GdkPixbuf.PixbufAnimation.new_from_file(path)
        if a.is_static_image(): self.pb = a.get_static_image().apply_embedded_orientation()
        else: self.anim = a; self.it = a.get_iter(None); self.pb = self.it.get_pixbuf()
        self.svg = path.lower().endswith((".svg", ".svgz"))
        self.size = self.pb.get_width(), self.pb.get_height()
        self.sharp, self.ready = {}, None

    def shown(self, pb, k):
        """The picture ready to put on the screen, k times its size. Kept, for scaling a photo takes far longer than showing it."""
        k = min(1, k)
        if not self.ready or self.ready[0] is not pb or self.ready[1] != k:
            small = pb if k == 1 else pb.scale_simple(max(1, round(pb.get_width() * k)), max(1, round(pb.get_height() * k)), GdkPixbuf.InterpType.BILINEAR)
            self.ready = pb, k, Gdk.cairo_surface_create_from_pixbuf(small, 1, None)
        return self.ready[2]

    def paint(self, cr, page, zoom, again):
        pb = self.pb
        k = 1
        if self.svg and zoom > 1.05 and not self.edits:             # draw vector pictures again at the size shown
            want = min(6000, int(self.size[0] * zoom))
            if want not in self.sharp:
                self.sharp.clear()
                try: self.sharp[want] = GdkPixbuf.Pixbuf.new_from_file_at_size(self.path, want, -1)
                except GLib.Error: self.sharp[want] = pb
            pb = self.sharp[want]; k = self.size[0] / pb.get_width()
        im = self.shown(pb, zoom * k * cr.get_target().get_device_scale()[0])
        cr.scale(self.size[0] * zoom / im.get_width(), self.size[1] * zoom / im.get_height())
        cr.set_source_surface(im, 0, 0)
        cr.get_source().set_filter(cairo.FILTER_NEAREST if zoom * k >= 3 else cairo.FILTER_GOOD)
        cr.paint()

    def change(self, pb): self.pb = pb; self.anim = None; self.edits += 1; self.size = pb.get_width(), pb.get_height()


def pdf_sizes(path):
    """Pages and their sizes in pixels at 96 dpi, as drawn (turned pages turned)."""
    def info(*extra):
        out = subprocess.run(["pdfinfo", *extra, path], capture_output=True, text=True, errors="replace", timeout=30)
        return out, out.stdout.splitlines()
    out, lines = info()
    fields = dict(l.split(":", 1) for l in lines if ":" in l)
    if out.returncode or "Pages" not in fields: raise ValueError((out.stderr.strip().splitlines() or ["This is not a PDF document."])[-1])
    n = int(fields["Pages"])

    def px(spec, rot):
        w, _, h = spec.split()[:3]
        s = (float(w) * 96 / 72, float(h) * 96 / 72)
        return s[::-1] if rot.strip() in ("90", "270") else s
    first = px(fields.get("Page size", "612 x 792"), fields.get("Page rot", "0"))
    sizes = [first] * n
    if 1 < n <= 3000:
        _, lines = info("-f", "1", "-l", str(n))
        rot = {}
        for l in lines:
            m = re.match(r"Page\s+(\d+)\s+rot:\s*(\d+)", l)
            if m: rot[int(m.group(1))] = m.group(2)
        for l in lines:
            m = re.match(r"Page\s+(\d+)\s+size:\s*(.+)", l)
            if m and 1 <= int(m.group(1)) <= n: sizes[int(m.group(1)) - 1] = px(m.group(2), rot.get(int(m.group(1)), "0"))
    return sizes


WORD = re.compile(r'<page width="([\d.]+)" height="([\d.]+)">|<line\b|<word xMin="([\d.]+)" yMin="([\d.]+)" xMax="([\d.]+)" yMax="([\d.]+)">(.*?)</word>', re.S)


def pdf_words(path, sizes):
    """For each page, [(x0, y0, x1, y1, text, line)] in page pixels, in reading order."""
    out = subprocess.run(["pdftotext", "-bbox-layout", "-enc", "UTF-8", path, "-"], capture_output=True, timeout=180)
    pages, k, line = [], 1.0, 0
    for m in WORD.finditer(out.stdout.decode("utf-8", "replace")):
        if m.group(1):
            n = len(pages)
            w = float(m.group(1)) or 1
            k = sizes[n][0] / w if n < len(sizes) else 96 / 72
            pages.append([]); continue
        if m.group(0) == "<line": line += 1; continue
        if pages:
            x0, y0, x1, y1 = (float(m.group(i)) * k for i in range(3, 7))
            pages[-1].append((x0, y0, x1, y1, html.unescape(m.group(7)), line))
    while len(pages) < len(sizes): pages.append([])
    return pages


def pdf_page(path, n, *size):
    """One page as a pixbuf. Plain pixels through a pipe: packing them as PNG first takes ten times as long."""
    data = subprocess.run(["pdftoppm", "-singlefile", *size, "-f", str(n), "-l", str(n), path], timeout=120, capture_output=True).stdout
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", data)
    if not m: raise ValueError("The page could not be drawn.")
    w, h = int(m.group(1)), int(m.group(2))
    return GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(data[m.end():m.end() + w * h * 3]), GdkPixbuf.Colorspace.RGB, False, 8, w, h, w * 3)


class Pdf:
    """Pages drawn by poppler's pdftoppm in the background, one under the other."""
    anim, edits, pb = None, 0, None

    def __init__(self, path):
        self.path = path
        self.sizes = pdf_sizes(path)
        self.pages = len(self.sizes)
        self.width = max(w for w, _ in self.sizes)
        self.tops, y = [], 0
        for _, h in self.sizes: self.tops.append(y); y += h + GAP
        self.size = (self.width, y - GAP)
        self.cache, self.wanted, self.busy, self.again = OrderedDict(), [], False, None
        self.words, self.reading = None, False

    def rect(self, n):
        """Page n (from 1) in document pixels."""
        w, h = self.sizes[n - 1]
        return (self.width - w) / 2, self.tops[n - 1], w, h

    def page_at(self, y):
        return max(1, min(self.pages, bisect.bisect_right(self.tops, y)))

    def paint(self, cr, page, zoom, again):
        x0, y0, x1, y1 = cr.clip_extents()
        dpi = max(36, min(400, round(96 * zoom)))
        want, last = [], 0
        for n in range(self.page_at(y0 / zoom - GAP), self.pages + 1):
            px, py, w, h = (v * zoom for v in self.rect(n))
            if py > y1: break
            last = n
            cr.set_source_rgba(0, 0, 0, .25); cr.rectangle(px + 2, py + 3, w, h); cr.fill()
            cr.set_source_rgb(1, 1, 1); cr.rectangle(px, py, w, h); cr.fill()
            got = self.cache.get((n, dpi)) or next((v for (p, _), v in reversed(list(self.cache.items())) if p == n), None)
            if (n, dpi) not in self.cache: want.append((n, dpi))
            if got:
                cr.save(); cr.translate(px, py); cr.scale(w / got.get_width(), h / got.get_height())
                cr.set_source_surface(got, 0, 0); cr.get_source().set_filter(cairo.FILTER_GOOD); cr.paint(); cr.restore()
        if last and last < self.pages and (last + 1, dpi) not in self.cache: want.append((last + 1, dpi))         # the page that comes next
        self.wanted, self.again = want, again
        self.work()

    def work(self):
        if self.busy or not self.wanted: return
        (page, dpi), self.busy = self.wanted.pop(0), True

        def go():
            im = None
            try: im = Gdk.cairo_surface_create_from_pixbuf(pdf_page(self.path, page, "-r", str(dpi)), 1, None)
            except (OSError, ValueError, GLib.Error, subprocess.TimeoutExpired): pass
            GLib.idle_add(done, im)

        def done(im):
            self.busy = False
            if im:
                self.cache[(page, dpi)] = im; room = 160 << 20                       # keep pages up to 160 MB
                for k, v in reversed(list(self.cache.items())):
                    room -= v.get_stride() * v.get_height()
                    if room < 0 and k != (page, dpi): del self.cache[k]
                if self.again: self.again()
            self.work()
            return False
        threading.Thread(target=go, daemon=True).start()

    def read_text(self, then):
        """The words of every page, once, in the background."""
        if self.words is not None: then(); return
        if self.reading: return
        self.reading = True

        def go():
            try: words = pdf_words(self.path, self.sizes)
            except (OSError, subprocess.TimeoutExpired): words = [[] for _ in self.sizes]
            GLib.idle_add(lambda: (setattr(self, "words", words), then(), False)[-1])
        threading.Thread(target=go, daemon=True).start()

    def page_picture(self, n, dpi=150): return pdf_page(self.path, n, "-r", str(dpi))


def adjusted(pb, exposure, contrast, saturation):
    """Brighter or darker, more or less contrast, more or less colour."""
    w, h = pb.get_width(), pb.get_height()
    orig = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    c = cairo.Context(orig); Gdk.cairo_set_source_pixbuf(c, pb, 0, 0); c.paint()
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    cr = cairo.Context(s); cr.set_source_surface(orig); cr.paint()
    if contrast > 0: cr.set_operator(cairo.OPERATOR_OVERLAY); cr.set_source_surface(orig); cr.paint_with_alpha(min(1, contrast))
    elif contrast < 0: cr.set_operator(cairo.OPERATOR_ATOP); cr.set_source_rgb(.5, .5, .5); cr.paint_with_alpha(min(.9, -contrast * .8))
    if exposure > 0: cr.set_operator(cairo.OPERATOR_SCREEN); cr.set_source_rgb(exposure * .7, exposure * .7, exposure * .7); cr.paint()
    elif exposure < 0: g = 1 + exposure * .8; cr.set_operator(cairo.OPERATOR_MULTIPLY); cr.set_source_rgb(g, g, g); cr.paint()
    cr.set_operator(cairo.OPERATOR_DEST_IN); cr.set_source_surface(orig); cr.paint()          # keep the original transparency
    s.flush()
    out = Gdk.pixbuf_get_from_surface(s, 0, 0, w, h)
    if not pb.get_has_alpha(): out = pictures.flat(out)
    if abs(saturation - 1) > .01: out.saturate_and_pixelate(out, saturation, False)
    return out


class Viewer(Window):
    def __init__(self, app, path):
        super().__init__(app, os.path.basename(path), 640, 520)
        self.doc, self.path, self.page, self.zoom, self.fit, self.sel, self.crop, self.slides, self.kin = None, path, 1, 1.0, True, None, False, 0, []
        self.tsel, self.selecting, self.found, self.at_found, self.syncing = None, False, [], -1, False
        self.past, self.future, self.near, self.loading, self.items, self.images, self.todo, self.drawing = [], [], OrderedDict(), None, None, [], set(), False
        self.settling, self.spot, self._shown_zoom = False, 0, 0
        t = self.add_toolbar()
        self.b = {n: t.tool(i, l, f) for n, i, l, f in (("prev", "go-previous", "Previous", self.act_previous), ("next", "go-next", "Next", self.act_next))}
        t.space(False, line=True)
        t.tool("zoom-in", "Zoom In", self.act_zoom_in); t.tool("zoom-out", "Zoom Out", self.act_zoom_out); t.tool("zoom-fit-best", "Fit", self.act_fit); t.tool("zoom-original", "Actual Size", self.act_actual)
        t.space(False, line=True)
        self.b["left"] = t.tool("object-rotate-left", "Left", self.act_rotate_left); self.b["right"] = t.tool("object-rotate-right", "Right", self.act_rotate_right); self.b["crop"] = t.tool("image-crop", "Crop", self.act_crop)
        self.b["desk"] = t.tool("pref-desktop", "Desktop", self.act_wallpaper, tip="Use this picture as the desktop picture")
        t.space(True)
        self.b["find"] = t.tool("system-search", "Search", self.act_find); self.b["find"].set_no_show_all(True)
        t.tool("view-list", "Sidebar", self.act_sidebar)

        # find bar
        self.findbar = Gtk.Revealer(transition_type=Gtk.RevealerTransitionType.SLIDE_DOWN)
        self.query = Gtk.SearchEntry(placeholder_text="Search the text", width_chars=26)
        self.query.connect("search-changed", lambda e: self.search()); self.query.connect("activate", lambda e: self.next_found(1))
        self.query.connect("stop-search", lambda e: self.close_find())
        self.found_label = label("", "aqua-small")
        fb = hbox(self.query, button("◀", lambda: self.next_found(-1)), button("▶", lambda: self.next_found(1)), self.found_label, None, button("Done", self.close_find), spacing=6)
        fb.set_margin_start(8); fb.set_margin_end(8); fb.set_margin_top(4); fb.set_margin_bottom(4)
        self.findbar.add(fb)
        self.box.pack_start(self.findbar, False, False, 0)

        self.bar = label("", "aqua-small", x=.5); self.bar.get_style_context().add_class("finder-status")
        self.box.pack_start(self.bar, False, False, 0)
        self.area = Gtk.DrawingArea(can_focus=True)
        M = Gdk.EventMask
        self.area.add_events(M.BUTTON_PRESS_MASK | M.BUTTON_RELEASE_MASK | M.POINTER_MOTION_MASK | M.SCROLL_MASK | M.SMOOTH_SCROLL_MASK)
        for s, f in (("draw", self.draw), ("button-press-event", self.press), ("motion-notify-event", self.motion), ("button-release-event", self.release), ("scroll-event", self.wheel)): self.area.connect(s, f)
        self.sw = scrolled(self.area, corner=True); self.sw.get_style_context().add_class("viewer")
        self.sw.connect("size-allocate", lambda *a: self.fit and GLib.idle_add(self.fitted))
        self.sw.get_vadjustment().connect("value-changed", lambda *a: self.scrolled_to())
        self.sw.get_child().set_focus_vadjustment(Gtk.Adjustment())     # or GTK goes to the top whenever the page gets the focus

        # sidebar: pages, or the pictures in the folder
        self.thumbs = Gtk.ListBox(selection_mode=Gtk.SelectionMode.SINGLE, activate_on_single_click=True)
        self.thumbs.get_style_context().add_class("view")
        self.thumbs.connect("row-selected", self.thumb_chosen)
        ts = self.thumb_sw = scrolled(self.thumbs, Gtk.PolicyType.NEVER); ts.set_size_request(THUMB + 44, -1)
        for x in ("value-changed", "changed"): ts.get_vadjustment().connect(x, lambda *a: self.draw_thumbs())
        self.side = Gtk.Revealer(transition_type=Gtk.RevealerTransitionType.SLIDE_LEFT, reveal_child=False)
        sb = Gtk.Box(); sb.pack_start(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL), False, False, 0); sb.pack_start(ts, True, True, 0)
        self.side.add(sb)
        mid = Gtk.Box(); mid.pack_start(self.sw, True, True, 0); mid.pack_start(self.side, False, False, 0)
        self.box.pack_start(mid, True, True, 0)

        takes_files(self.area, app.open_files)
        self.connect("key-press-event", self.keys); self.connect("destroy", self._gone)
        self.anim_id = 0
        if not self.load(path): return
        self.watch = self.conf_changed; conf.watch(self.watch)
        self.first_size()
        self.show_all()
        self.area.grab_focus()

    def _gone(self, *a):
        for i in (self.anim_id, self.slides):
            if i: GLib.source_remove(i)
        conf.unwatch(getattr(self, "watch", None))
        self.doc, self.todo = None, set()

    def pdf(self): return isinstance(self.doc, Pdf)

    # --- loading
    def load(self, path):
        try: doc = Pdf(path) if Gio.content_type_guess(path, None)[0] == "application/pdf" else self.take_near(path) or Picture(path)
        except (GLib.Error, ValueError, OSError, subprocess.TimeoutExpired) as e:
            alert(self if self.get_visible() else None, "“%s” could not be opened." % os.path.basename(path), getattr(e, "message", str(e))); return False
        if self.anim_id: GLib.source_remove(self.anim_id); self.anim_id = 0
        was = self.path
        self.doc, self.path, self.page, self.sel, self.crop, self.tsel, self.past, self.future = doc, path, 1, None, False, None, [], []
        self._shown_zoom = 0
        if isinstance(doc, Pdf) and doc.pages <= 400: doc.read_text(lambda: self.area.queue_draw())
        self.found, self.at_found = [], -1
        self.set_title(os.path.basename(path)); self.app.remember(path); self.set_modified(False)
        folder = os.path.dirname(path) or "."
        old_kin = self.kin
        if not self.kin or path not in self.kin: self.find_kin(folder)
        if doc.anim: self.anim_id = GLib.timeout_add(max(20, doc.it.get_delay_time()), self.frame)
        if self.fit: self.fitted()
        else: self.resized()
        if self.pdf() or self.kin is not old_kin: self.fill_thumbs()
        else: self.sync_thumbs()
        if not self.pdf(): self.look_ahead(was)
        if self.findbar.get_reveal_child():
            if self.pdf(): self.search()
            else: self.close_find()
        self.update()
        return True

    def find_kin(self, folder):
        """The pictures beside this one, in the order in which the Finder shows them."""
        kinds = readable(); self.sorted_by = sorting()
        try: self.kin = files_in(folder, lambda n: not n.startswith(".") and Gio.content_type_guess(n, None)[0] in kinds)
        except GLib.Error: self.kin = [self.path]

    def conf_changed(self):
        """The Finder sorts differently now, and so do we."""
        if not self.doc or self.sorted_by == sorting(): return
        self.find_kin(os.path.dirname(self.path) or ".")
        if not self.pdf(): self.fill_thumbs(); self.look_ahead(self.path)
        self.update()

    def take_near(self, path):
        """A picture made ready beforehand, unless the file has changed since."""
        when, doc = self.near.pop(path, (None, None))
        try: return doc if doc and when == os.stat(path).st_mtime_ns else None
        except OSError: return None

    def look_ahead(self, was):
        """Open the next picture in the background, so that leafing through a folder does not wait."""
        if len(self.kin) < 2 or self.path not in self.kin: return
        n = self.kin.index(self.path); by = -1 if was == self.kin[(n + 1) % len(self.kin)] and len(self.kin) > 2 else 1
        p = self.kin[(n + by) % len(self.kin)]
        if p in self.near or self.loading: return
        self.loading = p

        def go():
            got = None
            try:
                _, w, h = GdkPixbuf.Pixbuf.get_file_info(p)
                if 0 < w * h <= 50e6: got = os.stat(p).st_mtime_ns, Picture(p)
            except (GLib.Error, OSError): pass
            GLib.idle_add(done, got)

        def done(got):
            self.loading = None
            if self.doc and got and not got[1].anim:
                self.near[p] = got
                while len(self.near) > 2: self.near.popitem(last=False)
            return False
        threading.Thread(target=go, daemon=True).start()

    def frame(self):
        d = self.doc
        if not d or not d.anim: self.anim_id = 0; return False
        d.it.advance(None); d.pb = d.it.get_pixbuf(); self.area.queue_draw()
        self.anim_id = GLib.timeout_add(max(20, d.it.get_delay_time()), self.frame)
        return False

    def first_size(self):
        m = Gdk.Display.get_default().get_primary_monitor() or Gdk.Display.get_default().get_monitor(0)
        a = m.get_workarea()
        w, h = self.doc.sizes[0] if self.pdf() else self.doc.size
        k = min(1, (a.width * .8) / w, (a.height * .8 - 110) / h)
        self.resize(int(max(480, w * k + 18)), int(max(320, h * k + 95)))

    def update(self):
        d = self.doc
        if not d: return
        pdf = self.pdf()
        self.b["prev"].set_sensitive(self.page > 1 if pdf else len(self.kin) > 1); self.b["next"].set_sensitive(self.page < d.pages if pdf else len(self.kin) > 1)
        for n in ("left", "right", "crop", "desk"): self.b[n].set_sensitive(not pdf)
        self.b["find"].set_visible(pdf)
        for n in ("rotate-left", "rotate-right", "flip-h", "flip-v", "crop", "save", "save-as", "wallpaper", "adjust-size", "adjust-color", "black-white"): self.enable(n, not pdf)
        self.enable("undo", bool(self.past)); self.enable("redo", bool(self.future))
        for n in ("find", "find-next", "find-previous", "go-to-page"): self.enable(n, pdf)
        z = "%d%%" % round(self.zoom * 100)
        if pdf:
            extra = ""
            if self.tsel: extra = " — %d words selected" % self.tsel_count()
            elif self.found: extra = " — %d found" % len(self.found)
            self.bar.set_text("Page %d of %d — %s%s" % (self.page, d.pages, z, extra))
        elif self.crop: self.bar.set_text("Drag over the part to keep, then press Return. Escape cancels.")
        else:
            w, h = d.size
            try: size = human_size(os.path.getsize(self.path))
            except OSError: size = "?"
            self.bar.set_text("%d × %d pixels, %s — %s%s" % (w, h, size, z, " — %d of %d" % (self.kin.index(self.path) + 1, len(self.kin)) if self.path in self.kin and len(self.kin) > 1 else ""))

    def say(self, text):
        """A short note in the status line."""
        self.bar.set_text(text)
        GLib.timeout_add_seconds(4, lambda: (self.update(), False)[1])

    # --- size on screen
    def fitted(self):
        if not self.doc: return False
        a = self.sw.get_allocation()
        if a.width < 40: return False                                # not laid out yet
        w, h = self.doc.sizes[self.page - 1] if self.pdf() else self.doc.size
        if self.pdf(): w = self.doc.width
        z = max(.01, min((a.width - 18) / w, (a.height - 4) / h))
        if not getattr(self, "full", False) and not self.pdf() and not getattr(self.doc, "svg", False): z = min(z, 1)
        if abs(z - self.zoom) > .001: self.zoom = z
        self.resized()
        return False

    def resized(self):
        w, h = self.doc.size
        if self.pdf(): self.area.set_size_request(int(w * self.zoom), int(h * self.zoom))
        else: self.area.set_size_request(-1 if self.fit else int(w * self.zoom), -1 if self.fit else int(h * self.zoom))
        if self.pdf() and abs(self.zoom - self._shown_zoom) > 1e-4:       # keep the same lines in view at the new size
            if not self.settling: self.spot = self.sw.get_vadjustment().get_value() / self._shown_zoom if self._shown_zoom else 0; self.settling = self.syncing = True; GLib.idle_add(self.settle)
            self._shown_zoom = self.zoom
        self.area.queue_draw(); self.update()

    def scroll(self, y): self.spot = y / self.zoom; self.sw.get_vadjustment().set_value(y)

    def settle(self):
        """The document has its new size: go back to where one was reading."""
        self.settling = False
        if self.doc: self.sw.get_vadjustment().set_value(self.spot * self.zoom); self.syncing = False; self.scrolled_to()
        return False

    def set_zoom(self, z): self.fit = False; self.zoom = max(.02, min(20, z)); self.resized()
    def act_zoom_in(self): self.set_zoom(self.zoom * 1.25)
    def act_zoom_out(self): self.set_zoom(self.zoom / 1.25)
    def act_actual(self): self.set_zoom(1)
    def act_fit(self): self.fit = True; self.area.set_size_request(-1, -1); GLib.idle_add(self.fitted)

    def offset(self):
        w, h = self.doc.size[0] * self.zoom, self.doc.size[1] * self.zoom
        high = min(self.area.get_allocated_height(), max(h, self.sw.get_vadjustment().get_page_size()))           # a new size takes a moment to arrive
        return max(0, round((self.area.get_allocated_width() - w) / 2)), max(0, round((high - h) / 2))

    def scrolled_to(self):
        if not self.pdf() or self.syncing or self.sw.get_allocated_width() < 40: return
        v = self.sw.get_vadjustment()
        _, oy = self.offset()
        p = self.doc.page_at((v.get_value() + v.get_page_size() / 3 - oy) / self.zoom)
        if p != self.page: self.page = p; self.update(); self.sync_thumbs()

    def draw(self, w, cr):
        full = getattr(self, "full", False)
        cr.set_source_rgb(*((0, 0, 0) if full else (.16, .165, .18) if dark() else (.86, .87, .89))); cr.paint()
        if not self.doc: return
        ox, oy = self.offset()
        dw, dh = self.doc.size[0] * self.zoom, self.doc.size[1] * self.zoom
        if not full and not self.pdf():
            cr.set_source_rgba(0, 0, 0, .25); cr.rectangle(ox + 2, oy + 3, dw, dh); cr.fill()
        if getattr(self.doc.pb, "get_has_alpha", lambda: False)():
            cr.save(); cr.rectangle(ox, oy, dw, dh); cr.clip(); cr.set_source_rgb(1, 1, 1); cr.paint(); cr.set_source_rgb(.88, .88, .88)
            c = Gdk.cairo_get_clip_rectangle(cr)[1]
            for y in range((c.y - oy) // 8 * 8 + oy, c.y + c.height, 8):
                for x in range((c.x - ox) // 16 * 16 + ox + ((y - oy) // 8 % 2) * 8, c.x + c.width, 16): cr.rectangle(x, y, 8, 8)
            cr.fill(); cr.restore()
        cr.save(); cr.translate(ox, oy); self.doc.paint(cr, self.page, self.zoom, self.area.queue_draw); cr.restore()
        if self.pdf(): self.draw_marks(cr, ox, oy)
        if self.crop and self.sel:
            x0, y0, x1, y1 = self.box_()
            z = self.zoom
            cr.set_fill_rule(cairo.FILL_RULE_EVEN_ODD); cr.set_source_rgba(0, 0, 0, .5)
            cr.rectangle(ox, oy, dw, dh); cr.rectangle(ox + x0 * z, oy + y0 * z, (x1 - x0) * z, (y1 - y0) * z); cr.fill()
            cr.set_source_rgb(1, 1, 1); cr.set_line_width(1); cr.rectangle(ox + x0 * z + .5, oy + y0 * z + .5, (x1 - x0) * z, (y1 - y0) * z); cr.stroke()

    def draw_marks(self, cr, ox, oy):
        """Found words in yellow, the current one in orange, selected text in blue."""
        d, z = self.doc, self.zoom
        if d.words is None: return
        _, y0, _, y1 = cr.clip_extents()
        first, last = d.page_at((y0 - oy) / z - GAP), d.page_at((y1 - oy) / z)

        def box(p, i, rgba):
            px, py, _, _ = d.rect(p)
            x0_, y0_, x1_, y1_ = d.words[p - 1][i][:4]
            cr.set_source_rgba(*rgba); cr.rectangle(ox + (px + x0_) * z - 1, oy + (py + y0_) * z - 1, (x1_ - x0_) * z + 2, (y1_ - y0_) * z + 2); cr.fill()
        cr.save(); cr.set_operator(cairo.OPERATOR_MULTIPLY)
        for k, (p, a, b) in enumerate(self.found):
            if first <= p <= last:
                for i in range(a, b + 1): box(p, i, (1, .55, .1, 1) if k == self.at_found else (1, .93, .25, 1))
        if self.tsel:
            (pa, ia), (pb_, ib) = sorted(self.tsel)
            for p in range(max(pa, first), min(pb_, last) + 1):
                lo = ia if p == pa else 0
                hi = ib if p == pb_ else len(d.words[p - 1]) - 1
                for i in range(lo, hi + 1): box(p, i, (.62, .78, 1, 1))
        cr.restore()

    def box_(self):
        x0, y0, x1, y1 = self.sel
        w, h = self.doc.size
        return max(0, int(min(x0, x1))), max(0, int(min(y0, y1))), min(int(w), int(math.ceil(max(x0, x1)))), min(int(h), int(math.ceil(max(y0, y1))))

    # --- PDF text
    def doc_point(self, ex, ey):
        ox, oy = self.offset()
        return (ex - ox) / self.zoom, (ey - oy) / self.zoom

    def word_at(self, x, y, near=False):
        """(page, index) of the word at a document point; with near, the closest word on that page."""
        d = self.doc
        if d.words is None: return None
        p = d.page_at(y)
        px, py, _, _ = d.rect(p)
        lx, ly = x - px, y - py
        ws = d.words[p - 1]
        for i, (x0, y0, x1, y1, *_r) in enumerate(ws):
            if x0 - 2 <= lx <= x1 + 2 and y0 - 2 <= ly <= y1 + 2: return (p, i)
        if not near or not ws: return None
        best = min(range(len(ws)), key=lambda i: (max(0, ws[i][1] - ly, ly - ws[i][3]) * 4) + max(0, ws[i][0] - lx, lx - ws[i][2]))
        return (p, best)

    def tsel_words(self):
        if not self.tsel or self.doc.words is None: return []
        (pa, ia), (pb_, ib) = sorted(self.tsel)
        out = []
        for p in range(pa, pb_ + 1):
            ws = self.doc.words[p - 1]
            lo, hi = (ia if p == pa else 0), (ib if p == pb_ else len(ws) - 1)
            out += [(p, ws[i]) for i in range(lo, hi + 1)]
        return out

    def tsel_count(self): return len(self.tsel_words())

    def tsel_text(self):
        out, last = [], None
        for p, w in self.tsel_words():
            if last is not None: out.append("\n\n" if p != last[0] else "\n" if w[5] != last[1] else " ")
            out.append(w[4]); last = (p, w[5])
        return "".join(out)

    def search(self):
        if not self.pdf(): return
        q = " ".join(self.query.get_text().lower().split())
        self.found, self.at_found = [], -1
        if not q: self.found_label.set_text(""); self.area.queue_draw(); self.update(); return
        if self.doc.words is None:
            self.found_label.set_text("Reading the text…")
            self.doc.read_text(self.search); return
        for n, ws in enumerate(self.doc.words, 1):
            starts, parts, pos = [], [], 0
            for w in ws: starts.append(pos); s = w[4].lower(); parts.append(s); pos += len(s) + 1
            full = " ".join(parts)
            i = full.find(q)
            while i >= 0:
                self.found.append((n, bisect.bisect_right(starts, i) - 1, bisect.bisect_right(starts, i + len(q) - 1) - 1))
                i = full.find(q, i + 1)
        if not any(self.doc.words): self.found_label.set_text("This document has no text to search.")
        elif not self.found: self.found_label.set_text("Not found")
        else:
            here = next((k for k, f in enumerate(self.found) if f[0] >= self.page), 0)
            self.at_found = here - 1; self.next_found(1); return
        self.area.queue_draw(); self.update()

    def next_found(self, by):
        if not self.found: return
        self.at_found = (self.at_found + by) % len(self.found)
        p, a, _ = self.found[self.at_found]
        self.found_label.set_text("%d of %d" % (self.at_found + 1, len(self.found)))
        self.show_word(p, a)
        self.area.queue_draw(); self.update()

    def show_word(self, p, i):
        px, py, _, _ = self.doc.rect(p)
        x0, y0, x1, y1 = self.doc.words[p - 1][i][:4]
        ox, oy = self.offset()
        v, h = self.sw.get_vadjustment(), self.sw.get_hadjustment()
        y = oy + (py + y0) * self.zoom
        if not v.get_value() + 20 < y < v.get_value() + v.get_page_size() - 40: self.scroll(max(0, y - v.get_page_size() / 3))
        x = ox + (px + x0) * self.zoom
        if not h.get_value() < x < h.get_value() + h.get_page_size() - 40: h.set_value(max(0, x - h.get_page_size() / 3))

    def act_find(self):
        if not self.pdf(): return
        self.findbar.set_reveal_child(True); self.query.grab_focus()
        self.doc.read_text(lambda: None)

    def act_find_next(self): self.next_found(1)
    def act_find_previous(self): self.next_found(-1)

    def close_find(self):
        self.findbar.set_reveal_child(False); self.found, self.at_found = [], -1
        self.area.queue_draw(); self.area.grab_focus(); self.update()

    # --- pointer: pan, select text, or choose what to keep
    def press(self, w, e):
        self.area.grab_focus()
        if e.button == 3: self.context_menu(e); return True
        if e.button in (8, 9): (self.act_previous if e.button == 8 else self.act_next)(); return True
        if e.button != 1: return False
        if self.pdf() and self.doc.words is not None:
            hit = self.word_at(*self.doc_point(e.x, e.y))
            if e.type == Gdk.EventType._2BUTTON_PRESS and hit: self.tsel = [hit, hit]; self.area.queue_draw(); self.update(); return True
            if e.type == Gdk.EventType._3BUTTON_PRESS and hit:
                ws = self.doc.words[hit[0] - 1]; line = ws[hit[1]][5]
                ids = [i for i, x in enumerate(ws) if x[5] == line]
                self.tsel = [(hit[0], ids[0]), (hit[0], ids[-1])]; self.area.queue_draw(); self.update(); return True
            if hit and e.type == Gdk.EventType.BUTTON_PRESS:
                self.tsel, self.selecting = [hit, hit], True; self.area.queue_draw(); return True
        if self.tsel: self.tsel = None; self.area.queue_draw(); self.update()
        if e.type == Gdk.EventType._2BUTTON_PRESS and not self.crop: self.act_fullscreen(); return True
        if self.crop:
            ox, oy = self.offset(); x, y = (e.x - ox) / self.zoom, (e.y - oy) / self.zoom; self.sel = [x, y, x, y]
        else: self.grip = (e.x_root, e.y_root, self.sw.get_hadjustment().get_value(), self.sw.get_vadjustment().get_value())
        if self.pdf(): self.doc.read_text(lambda: None)
        return True

    def motion(self, w, e):
        if not e.state & Gdk.ModifierType.BUTTON1_MASK:
            if self.pdf() and self.doc.words is not None:
                over = self.word_at(*self.doc_point(e.x, e.y)) is not None
                if over != getattr(self, "_ibeam", False):
                    self._ibeam = over
                    self.area.get_window().set_cursor(Gdk.Cursor.new_from_name(self.get_display(), "text") if over else None)
            return False
        if self.selecting:
            hit = self.word_at(*self.doc_point(e.x, e.y), near=True)
            if hit and hit != self.tsel[1]: self.tsel[1] = hit; self.area.queue_draw(); self.update()
        elif self.crop and self.sel:
            ox, oy = self.offset(); self.sel[2:] = [(e.x - ox) / self.zoom, (e.y - oy) / self.zoom]; self.area.queue_draw()
        elif getattr(self, "grip", None):
            x, y, h, v = self.grip
            self.sw.get_hadjustment().set_value(h + x - e.x_root); self.sw.get_vadjustment().set_value(v + y - e.y_root)
        return True

    def release(self, w, e): self.grip = None; self.selecting = False; return False

    def wheel(self, w, e):
        dy = e.get_scroll_deltas()[2] if e.direction == Gdk.ScrollDirection.SMOOTH else {Gdk.ScrollDirection.UP: -1, Gdk.ScrollDirection.DOWN: 1}.get(e.direction, 0)
        if e.state & Gdk.ModifierType.CONTROL_MASK: self.set_zoom(self.zoom * 1.15 ** -dy); return True
        return False

    def keys(self, w, e):
        k, m = Gdk.keyval_name(e.keyval), e.state & Gtk.accelerator_get_default_mod_mask()
        if m & ~Gdk.ModifierType.SHIFT_MASK: return False
        if self.query.has_focus(): return False
        if k == "Escape":
            if self.crop: self.crop, self.sel = False, None; self.update(); self.area.queue_draw()
            elif self.findbar.get_reveal_child(): self.close_find()
            elif self.tsel: self.tsel = None; self.area.queue_draw(); self.update()
            elif getattr(self, "full", False): self.act_fullscreen()
            return True
        if k in ("Return", "KP_Enter") and self.crop: self.do_crop(); return True
        if self.pdf() and k in ("Up", "Down", "space"):
            v = self.sw.get_vadjustment(); step = v.get_page_size() * (.9 if k == "space" else .1)
            v.set_value(v.get_value() + (-step if k == "Up" else step)); return True
        fn = {"Left": self.act_previous, "Page_Up": self.act_previous, "BackSpace": self.act_previous, "Right": self.act_next, "Page_Down": self.act_next, "space": self.act_next, "plus": self.act_zoom_in, "equal": self.act_zoom_in,
              "KP_Add": self.act_zoom_in, "minus": self.act_zoom_out, "KP_Subtract": self.act_zoom_out, "0": self.act_fit, "1": self.act_actual, "f": self.act_fullscreen, "F11": self.act_fullscreen,
              "Home": lambda: self.go_page(1) if self.pdf() else None, "End": lambda: self.go_page(self.doc.pages) if self.pdf() else None}.get(k)
        if fn: fn(); return True
        return False

    def context_menu(self, e):
        pdf = self.pdf()
        rows = [("Copy", "win.copy")]
        if pdf: rows += [("Select All", "win.select-all"), ("Find…", "win.find"), ("Go to Page…", "win.go-to-page")]
        else: rows += [None, ("Set as Desktop Picture", "win.wallpaper"), None, ("Rotate Left", "win.rotate-left"), ("Rotate Right", "win.rotate-right"), ("Adjust Size…", "win.adjust-size"), ("Adjust Color…", "win.adjust-color")]
        rows += [None, ("Export…", "win.export"), ("Show in Finder", "win.reveal"), ("Show Info", "win.info")]
        if not pdf: rows += [None, ("Move to Trash", "win.trash")]
        popup(self, rows, e)

    # --- moving about
    def go_page(self, p):
        p = max(1, min(self.doc.pages, p))
        _, oy = self.offset()
        self.page = p
        self.syncing = True
        self.scroll(oy + self.doc.tops[p - 1] * self.zoom - (6 if p > 1 else 0))
        self.syncing = self.settling
        self.update(); self.sync_thumbs()

    def turn(self, by):
        d = self.doc
        if self.pdf(): self.go_page(self.page + by); return
        if len(self.kin) < 2 or self.modified and self.on_close(): return
        n = self.kin.index(self.path) if self.path in self.kin else 0
        self.fit = True; self.area.set_size_request(-1, -1)
        for k in range(1, len(self.kin)):
            p = self.kin[(n + by * k) % len(self.kin)]
            if os.path.exists(p): self.load(p); break

    def act_next(self): self.turn(1)
    def act_previous(self): self.turn(-1)

    def act_go_to_page(self):
        if not self.pdf(): return
        s = Gtk.SpinButton.new_with_range(1, self.doc.pages, 1); s.set_value(self.page); s.set_activates_default(True)
        alert(self, "Go to page:", "", ("Cancel", "Go"), lambda b: b == "Go" and self.go_page(int(s.get_value())), icon="cheetah-preview", extra=s); s.grab_focus()

    def act_fullscreen(self):
        self.full = not getattr(self, "full", False)
        for w in (self.toolbar, self.bar): w.set_visible(not self.full)
        if self.full: self.side.set_reveal_child(False)
        (self.fullscreen if self.full else self.unfullscreen)()
        if not self.full and self.slides: self.act_slideshow()
        self.act_fit()

    def act_slideshow(self):
        if self.slides: GLib.source_remove(self.slides); self.slides = 0; return
        if not getattr(self, "full", False): self.act_fullscreen()
        self.slides = GLib.timeout_add_seconds(4, lambda: self.turn(1) or True)

    # --- the sidebar
    def act_sidebar(self):
        self.side.set_reveal_child(not self.side.get_reveal_child())
        self.sync_thumbs()

    def fill_thumbs(self):
        """A row for every page or picture, made only once the sidebar is open."""
        self.items, self.todo = None, set()
        for c in self.thumbs.get_children(): c.destroy()
        if self.side.get_reveal_child(): self.sync_thumbs()

    def rows(self):
        if self.items is not None: return
        self.items = list(range(1, min(self.doc.pages, 1000) + 1)) if self.pdf() else self.kin[:600]
        self.images = []
        for t in self.items:
            path = isinstance(t, str)
            im = Gtk.Image(); im.set_size_request(THUMB, THUMB if path else int(THUMB * 1.3))
            l = Gtk.Label(label=os.path.basename(t) if path else str(t), ellipsize=Pango.EllipsizeMode.MIDDLE, max_width_chars=16); l.get_style_context().add_class("aqua-small")
            row = Gtk.ListBoxRow(); row.add(vbox(im, l, spacing=3, margin=6)); row.target = t
            self.thumbs.add(row); self.images.append(im)
        self.thumbs.show_all(); self.todo = set(range(len(self.items)))

    def draw_thumbs(self):
        """The small pictures in view and just below, one after another in the background."""
        if self.drawing or not self.todo or not self.side.get_reveal_child(): return
        a, n = self.thumb_sw.get_vadjustment(), len(self.items)
        if a.get_upper() <= a.get_page_size() * 1.01 and n > 20: return                      # not laid out yet
        first = int(a.get_value() / a.get_upper() * n); last = int((a.get_value() + 1.5 * a.get_page_size()) / a.get_upper() * n) + 1
        k = min((i for i in self.todo if first <= i <= last), default=None)
        if k is None: return
        items, t, path, self.drawing = self.items, self.items[k], self.path, True; self.todo.discard(k)

        def go():
            pb = None
            try: pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(t, THUMB, THUMB, True).apply_embedded_orientation() if isinstance(t, str) else pdf_page(path, t, "-scale-to", str(THUMB))
            except (GLib.Error, OSError, ValueError, subprocess.TimeoutExpired): pass
            GLib.idle_add(done, pb)

        def done(pb):
            self.drawing = False
            if pb and items is self.items: self.images[k].set_from_pixbuf(pb)
            self.draw_thumbs()
            return False
        threading.Thread(target=go, daemon=True).start()

    def sync_thumbs(self):
        if not self.side.get_reveal_child() or not self.doc: return
        self.rows(); GLib.idle_add(lambda: self.draw_thumbs())
        want = self.page if self.pdf() else self.path
        for row in self.thumbs.get_children():
            if row.target == want:
                if self.thumbs.get_selected_row() is not row:
                    self.syncing = True; self.thumbs.select_row(row); self.syncing = False
                    a = row.get_allocation(); adj = self.thumb_sw.get_vadjustment()
                    if adj and a.height > 1 and not adj.get_value() <= a.y <= adj.get_value() + adj.get_page_size() - a.height: adj.set_value(a.y)
                break

    def thumb_chosen(self, box, row):
        if self.syncing or not row: return
        if self.pdf(): self.go_page(row.target)
        elif row.target != self.path:
            if self.modified and self.on_close(): return
            self.fit = True; self.area.set_size_request(-1, -1); self.load(row.target)

    # --- changes
    def altered(self, pb):
        self.past.append((self.doc.pb, self.modified)); del self.past[:-12]; self.future.clear()
        self.changed(pb, True)

    def changed(self, pb, dirty): self.doc.change(pb); self.set_modified(dirty); self.sel = None; self.fitted() if self.fit else self.resized()

    def step_back(self, a, b):
        if not a: return
        pb, dirty = a.pop(); b.append((self.doc.pb, self.modified)); self.changed(pb, dirty)

    def act_undo(self): self.step_back(self.past, self.future)
    def act_redo(self): self.step_back(self.future, self.past)
    def act_rotate_left(self): self.altered(self.doc.pb.rotate_simple(R.COUNTERCLOCKWISE))
    def act_rotate_right(self): self.altered(self.doc.pb.rotate_simple(R.CLOCKWISE))
    def act_flip_h(self): self.altered(self.doc.pb.flip(True))
    def act_flip_v(self): self.altered(self.doc.pb.flip(False))
    def act_black_white(self): pb = self.doc.pb.copy(); pb.saturate_and_pixelate(pb, 0, False); self.altered(pb)

    def act_crop(self):
        if self.crop and self.sel: self.do_crop(); return
        self.crop, self.sel = not self.crop, None; self.update(); self.area.queue_draw()

    def do_crop(self):
        if self.sel:
            x0, y0, x1, y1 = self.box_()
            if x1 - x0 > 1 and y1 - y0 > 1: self.crop = False; self.altered(self.doc.pb.new_subpixbuf(x0, y0, x1 - x0, y1 - y0).copy()); return
        self.crop, self.sel = False, None; self.update(); self.area.queue_draw()

    def act_adjust_size(self):
        if self.pdf(): return
        w0, h0 = self.doc.pb.get_width(), self.doc.pb.get_height()
        ws, hs = Gtk.SpinButton.new_with_range(1, 30000, 1), Gtk.SpinButton.new_with_range(1, 30000, 1)
        ws.set_value(w0); hs.set_value(h0)
        keep = Gtk.CheckButton(label="Scale proportionally", active=True)
        sizes = [("", "Custom")] + [(str(k), "%d%%" % k) for k in (25, 50, 75, 150, 200)] + [("%dx%d" % s, "Fit in %d × %d" % s) for s in ((640, 480), (800, 600), (1024, 768), (1280, 1024), (1920, 1080), (3840, 2160))]
        pick = Gtk.ComboBoxText()
        for k, t in sizes: pick.append(k, t)
        pick.set_active_id("")
        busy = [False]

        def follow(src):
            if busy[0]: return
            busy[0] = True
            if keep.get_active():
                if src is ws: hs.set_value(max(1, round(ws.get_value() * h0 / w0)))
                else: ws.set_value(max(1, round(hs.get_value() * w0 / h0)))
            if src is not pick: pick.set_active_id("")
            busy[0] = False

        def preset(c):
            k = c.get_active_id()
            if not k: return
            busy[0] = True
            if "x" in k:
                bw, bh = map(int, k.split("x")); f = min(bw / w0, bh / h0)
            else: f = int(k) / 100
            ws.set_value(max(1, round(w0 * f))); hs.set_value(max(1, round(h0 * f)))
            busy[0] = False
        ws.connect("value-changed", follow); hs.connect("value-changed", follow); pick.connect("changed", preset)
        g = Gtk.Grid(column_spacing=8, row_spacing=6)
        for r, (t, wdg) in enumerate((("Size:", pick), ("Width:", ws), ("Height:", hs))):
            g.attach(label(t, x=1), 0, r, 1, 1); g.attach(wdg, 1, r, 1, 1)
        g.attach(label("pixels", "aqua-small"), 2, 1, 1, 1); g.attach(label("pixels", "aqua-small"), 2, 2, 1, 1); g.attach(keep, 1, 3, 2, 1)

        def go(b):
            if b != "OK": return
            w, h = int(ws.get_value()), int(hs.get_value())
            if (w, h) != (w0, h0): self.altered(self.doc.pb.scale_simple(w, h, GdkPixbuf.InterpType.HYPER))
        alert(self, "Adjust the size of the picture:", "Now %d × %d pixels." % (w0, h0), ("Cancel", "OK"), go, icon="cheetah-preview", extra=g)

    def act_adjust_color(self):
        if self.pdf(): return
        orig = self.doc.pb
        small = orig if orig.get_width() * orig.get_height() <= 1600 * 1200 else None
        vals = {"exposure": 0.0, "contrast": 0.0, "saturation": 1.0}
        g = Gtk.Grid(column_spacing=10, row_spacing=4)
        timer = [0]

        def show():
            timer[0] = 0
            src = small or orig.scale_simple(max(1, orig.get_width() // 3), max(1, orig.get_height() // 3), GdkPixbuf.InterpType.BILINEAR)
            prev = adjusted(src, vals["exposure"], vals["contrast"], vals["saturation"])
            if src is not orig: prev = prev.scale_simple(orig.get_width(), orig.get_height(), GdkPixbuf.InterpType.BILINEAR)
            self.doc.pb = prev; self.area.queue_draw()
            return False

        def changed(s, k):
            vals[k] = s.get_value()
            if not timer[0]: timer[0] = GLib.timeout_add(80, show)
        scales = {}
        for r, (k, t, lo, hi, a, b) in enumerate((("exposure", "Exposure:", -1, 1, "Darker", "Lighter"), ("contrast", "Contrast:", -1, 1, "Less", "More"), ("saturation", "Saturation:", 0, 2, "Grey", "Vivid"))):
            s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, lo, hi, .01); s.set_draw_value(False); s.set_size_request(220, -1); s.set_value(vals[k])
            s.add_mark((lo + hi) / 2, Gtk.PositionType.BOTTOM, None)
            s.connect("value-changed", changed, k); scales[k] = s
            g.attach(label(t, x=1), 0, r, 1, 1); g.attach(label(a, "aqua-small"), 1, r, 1, 1); g.attach(s, 2, r, 1, 1); g.attach(label(b, "aqua-small"), 3, r, 1, 1)
        g.attach(button("Reset", lambda: [scales[k].set_value(v) for k, v in (("exposure", 0), ("contrast", 0), ("saturation", 1))]), 2, 3, 1, 1)

        def go(b):
            if timer[0]: GLib.source_remove(timer[0]); timer[0] = 0
            self.doc.pb = orig
            if b == "OK" and (vals["exposure"], vals["contrast"], vals["saturation"]) != (0, 0, 1): self.altered(adjusted(orig, vals["exposure"], vals["contrast"], vals["saturation"]))
            else: self.area.queue_draw()
        alert(self, "Adjust Color", "Changes show in the window as you move the sliders.", ("Cancel", "OK"), go, icon="cheetah-preview", extra=g)

    # --- saving and exporting
    def write(self, path, then=None, kind=None, quality=92, pb=None):
        try: pictures.save(pb or self.doc.pb, path, kind or pictures.kind_for(path), quality)
        except ValueError as e: alert(self, str(e), "Choose Export… and pick one of the formats offered."); return
        except (GLib.Error, OSError) as e: alert(self, "The picture could not be saved.", getattr(e, "message", str(e))); return
        if pb is not None: self.say("Exported as “%s”." % os.path.basename(path)); return
        self.set_modified(False)
        self.past, self.future = [(p, True) for p, _ in self.past], [(p, True) for p, _ in self.future]        # what is on the disk is this one now
        self.near.pop(path, None)
        if then: then()
        elif path != self.path: self.kin = []; self.load(path)

    def act_save(self, then=None):
        if self.pdf() or not self.doc.edits: return
        if pictures.kind_for(self.path) in {f[0] for f in pictures.writable()}: self.write(self.path, then)
        else: self.act_export(then, keep=True)

    def act_save_as(self, then=None): self.act_export(then, keep=True)

    def act_export(self, then=None, keep=False):
        """Save a copy in another format: PNG, JPEG, WebP, TIFF and more."""
        fmts = pictures.writable()
        pick = Gtk.ComboBoxText()
        for k, t, _ in fmts: pick.append(k, t)
        cur = pictures.kind_for(self.path)
        pick.set_active_id(cur if cur in {f[0] for f in fmts} and not self.pdf() else "png")
        q = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 10, 100, 1); q.set_value(90); q.set_size_request(180, -1); q.set_value_pos(Gtk.PositionType.RIGHT)
        qrow = hbox(label("Quality:", x=1), q, spacing=8)
        g = vbox(hbox(label("Format:", x=1), pick, spacing=8), qrow, spacing=8)
        dpi = None
        if self.pdf():
            dpi = Gtk.ComboBoxText()
            for k in ("72", "150", "300"): dpi.append(k, k + " dpi")
            dpi.set_active_id("150"); g.pack_start(hbox(label("Resolution:", x=1), dpi, spacing=8), False, False, 0)
        f = lambda *a: qrow.set_sensitive(pick.get_active_id() in pictures.LOSSY); f(); pick.connect("changed", f)

        def chosen(b):
            if b != "Choose…": return
            kind = pick.get_active_id(); ext = next(x[2] for x in fmts if x[0] == kind)
            base = os.path.splitext(os.path.basename(self.path))[0] + (" page %d" % self.page if self.pdf() else "")
            quality, dots = q.get_value(), dpi and int(dpi.get_active_id())          # now: the sheet is gone by the time there is a name

            def done(p):
                if not os.path.splitext(p)[1]: p += "." + ext
                if self.pdf():
                    try: pb = self.doc.page_picture(self.page, dots)
                    except (GLib.Error, OSError, ValueError, subprocess.TimeoutExpired) as e: alert(self, "The page could not be exported.", getattr(e, "message", str(e))); return
                    self.write(p, kind=kind, quality=quality, pb=pb)
                elif keep: self.write(p, then, kind, quality)
                else: self.write(p, kind=kind, quality=quality, pb=self.doc.pb)
            file_dialog(self, save=True, title="Export", folder=os.path.dirname(self.path), name=base + "." + ext, done=done)
        what = "page %d" % self.page if self.pdf() else "“%s”" % os.path.basename(self.path)
        alert(self, ("Save " if keep else "Export ") + what + " as:", "", ("Cancel", "Choose…"), chosen, icon="cheetah-preview", extra=g)

    def on_close(self):
        self.quit_pending = False
        if not self.modified: return False
        self.quit_pending = True

        def go(b):
            self.quit_pending = False
            if b == "Don't Save": self.destroy()
            elif b == "Save": self.act_save(self.destroy)
        alert(self, "Do you want to save the changes to “%s”?" % os.path.basename(self.path), "Saving replaces the original picture.", ("Don't Save", "Cancel", "Save"), go)
        return True

    def act_copy(self):
        if self.query.has_focus(): self.query.emit("copy-clipboard"); return
        clip = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)
        if self.pdf():
            if self.tsel: clip.set_text(self.tsel_text(), -1); self.say("Copied %d words." % self.tsel_count())
            else: self.say("Drag over some text first, or choose Select All.")
        elif self.doc.pb: clip.set_image(self.doc.pb)

    def act_select_all(self):
        if self.query.has_focus(): self.query.select_region(0, -1); return
        if not self.pdf(): return

        def go():
            last = next((p for p in range(self.doc.pages, 0, -1) if self.doc.words[p - 1]), None)
            first = next((p for p in range(1, self.doc.pages + 1) if self.doc.words[p - 1]), None)
            if first: self.tsel = [(first, 0), (last, len(self.doc.words[last - 1]) - 1)]
            self.area.queue_draw(); self.update()
        self.doc.read_text(go)

    def act_wallpaper(self):
        if self.pdf(): return
        conf.set("desktop", "wallpaper", self.path)
        self.say("“%s” is now your desktop picture." % os.path.basename(self.path))

    def act_reveal(self):
        try: Gio.bus_get_sync(Gio.BusType.SESSION, None).call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems", GLib.Variant("(ass)", ([GLib.filename_to_uri(self.path)], "")), None, 0, -1, None, None)
        except GLib.Error: spawn("cheetah-finder", "--reveal", self.path)

    def act_info(self): Gio.bus_get_sync(Gio.BusType.SESSION, None).call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItemProperties", GLib.Variant("(ass)", ([GLib.filename_to_uri(self.path)], "")), None, 0, -1, None, None)

    def act_trash(self):
        if self.modified: return
        old = self.path
        if len(self.kin) > 1: self.turn(1)
        try: Gio.File.new_for_path(old).trash(None)
        except GLib.Error as e: alert(self, "The picture could not be moved to the Trash.", e.message); return
        if old in self.kin: self.kin.remove(old)
        if self.path == old: self.destroy()
        else: self.fill_thumbs(); self.update()

    def act_print(self):
        pdf = self.pdf()
        op = Gtk.PrintOperation(job_name=self.get_title(), embed_page_setup=True, n_pages=self.doc.pages)

        def page(o, ctx, n):
            cr, w, h = ctx.get_cairo_context(), ctx.get_width(), ctx.get_height()
            pb = self.doc.page_picture(n + 1, 300) if pdf else self.doc.pb
            k = min(w / pb.get_width(), h / pb.get_height()) if pdf else min(w / pb.get_width(), h / pb.get_height(), ctx.get_dpi_x() / 96)
            cr.translate((w - pb.get_width() * k) / 2, 0); cr.scale(k, k); Gdk.cairo_set_source_pixbuf(cr, pb, 0, 0); cr.paint()
        op.connect("draw-page", page)
        try: op.run(Gtk.PrintOperationAction.PRINT_DIALOG, self)
        except GLib.Error as e: alert(self, "The document could not be printed.", e.message)


class Preview(DocApp):
    ident, name, icon, blurb = "org.cheetah.Preview", "Preview", "cheetah-preview", "Looks at pictures and PDF documents."
    help_topic = "apps"
    filters = (("Pictures and PDF", ("image/*", "application/pdf")),)

    def menus(self):
        f, rows = self.file_menu(("Save", "win.save", "<Primary>s"), ("Save As…", "win.save-as", "<Primary><Shift>s"), ("Export…", "win.export", "<Primary><Alt>e"), None,
                                 ("Show Info", "win.info", "<Primary>i"), ("Show in Finder", "win.reveal", "<Primary><Alt>r"), ("Set as Desktop Picture", "win.wallpaper", "<Primary><Shift>d"),
                                 ("Move to Trash", "win.trash", "<Primary>BackSpace"), None, ("Print…", "win.print", "<Primary>p"))
        return [(f, rows[1:]),
                ("Edit", [("Undo", "win.undo", "<Primary>z"), ("Redo", "win.redo", "<Primary><Shift>z"), None, ("Copy", "win.copy", "<Primary>c"), ("Select All", "win.select-all", "<Primary>a"), None, ("Find…", "win.find", "<Primary>f"), ("Find Next", "win.find-next", "<Primary>g"), ("Find Previous", "win.find-previous", "<Primary><Shift>g")]),
                ("View", [("Sidebar", "win.sidebar", "<Primary><Alt>s"), None, ("Zoom In", "win.zoom-in", "<Primary>plus"), ("Zoom Out", "win.zoom-out", "<Primary>minus"), ("Actual Size", "win.actual", "<Primary>1"), ("Fit in Window", "win.fit", "<Primary>0"), None,
                          ("Next", "win.next"), ("Previous", "win.previous"), ("Go to Page…", "win.go-to-page", "<Primary>l"), None,
                          ("Full Screen", "win.fullscreen", "<Primary><Shift>f"), ("Slideshow", "win.slideshow", "<Primary><Alt>p")]),
                ("Image", [("Rotate Left", "win.rotate-left", "<Primary>Left"), ("Rotate Right", "win.rotate-right", "<Primary>Right"), None, ("Flip Horizontal", "win.flip-h"), ("Flip Vertical", "win.flip-v"), None,
                           ("Crop", "win.crop", "<Primary>k"), ("Adjust Size…", "win.adjust-size"), ("Adjust Color…", "win.adjust-color"), ("Make Black and White", "win.black-white"), None,
                           ("Set as Desktop Picture", "win.wallpaper")]), WINDOW, HELP]

    def new_window(self): self.act_open_first()

    def act_open_first(self):
        """Nothing to show yet, so ask for a file; leave if there is none."""
        self.hold()
        d = file_dialog(None, filters=[*self.filters, ("All Files", ("*",))], many=True, folder=GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_PICTURES), done=self.open_files)
        d.connect("destroy", lambda *a: GLib.idle_add(lambda: self.release() and False))
        d.present()

    def open_files(self, paths, options=()):
        for p in paths[:20]:
            if os.path.isdir(p): continue
            w = next((w for w in self.get_windows() if isinstance(w, Viewer) and w.path == p), None)
            if not w:
                w = Viewer(self, p)
                if not w.doc: w.destroy(); continue
            w.present_with_time(Gtk.get_current_event_time())


def main(): run(Preview())


if __name__ == "__main__": main()
