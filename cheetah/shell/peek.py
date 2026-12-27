"""The windows of a program, shown over its icon when the pointer rests there. A click brings one forward."""
import cairo

from ..ui import Gdk, GLib, Gtk, Pango, dark, see_through, x11

THUMB_W, THUMB_H, TITLE, PAD = 200, 128, 20, 10


class Peek(Gtk.Window):
    """One card for each window: its picture and its name."""

    def __init__(self, windows, thumbnail, chosen, entered, left, most):
        super().__init__(type=Gtk.WindowType.POPUP, app_paintable=True, type_hint=Gdk.WindowTypeHint.TOOLTIP)
        self.windows, self.chosen, self.over = list(windows), chosen, None
        self.pictures = [thumbnail(w) for w in self.windows]
        # as many in a row as the screen has room for, then another row
        self.across = max(1, min(len(self.windows), (most - PAD) // (THUMB_W + PAD)))
        down = (len(self.windows) + self.across - 1) // self.across
        self.w, self.h = PAD + self.across * (THUMB_W + PAD), PAD + down * (THUMB_H + TITLE + PAD)
        self.set_size_request(self.w, self.h)
        see_through(self, self.draw)
        M = Gdk.EventMask
        self.add_events(M.BUTTON_PRESS_MASK | M.BUTTON_RELEASE_MASK | M.POINTER_MOTION_MASK | M.ENTER_NOTIFY_MASK | M.LEAVE_NOTIFY_MASK)
        self.connect("enter-notify-event", lambda *a: entered())
        self.connect("leave-notify-event", lambda *a: (self.point(None), left()))
        self.connect("motion-notify-event", lambda w, e: self.point(self.card_at(e.x, e.y)))
        self.connect("button-release-event", self.release)

    def card(self, n): return PAD + (n % self.across) * (THUMB_W + PAD), PAD + (n // self.across) * (THUMB_H + TITLE + PAD)

    def card_at(self, x, y):
        for n in range(len(self.windows)):
            cx, cy = self.card(n)
            if cx <= x < cx + THUMB_W and cy <= y < cy + THUMB_H + TITLE: return n

    def point(self, n):
        if n != self.over: self.over = n; self.queue_draw()

    def release(self, w, e):
        n = self.card_at(e.x, e.y)
        if e.button == 1 and n is not None: self.chosen(self.windows[n])
        return True

    def draw(self, w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        night = dark()
        rounded(cr, .5, .5, self.w - 1, self.h - 1, 10)
        cr.set_source_rgba(*((.12, .125, .14, .94) if night else (.96, .97, .99, .94))); cr.fill_preserve()
        cr.set_source_rgba(0, 0, 0, .35); cr.set_line_width(1); cr.stroke()
        lay = self.create_pango_layout(""); lay.set_width(THUMB_W * Pango.SCALE); lay.set_ellipsize(Pango.EllipsizeMode.END); lay.set_alignment(Pango.Alignment.CENTER)
        from gi.repository import PangoCairo
        for n, win in enumerate(self.windows):
            x, y = self.card(n)
            if n == self.over:
                rounded(cr, x - 5, y - 5, THUMB_W + 10, THUMB_H + TITLE + 10, 7); cr.set_source_rgba(.35, .55, .9, .45); cr.fill()
            s = self.pictures[n]
            if s:
                sx, sy = s.get_device_scale()
                sw, sh = s.get_width() / sx, s.get_height() / sy
                k = min(THUMB_W / sw, THUMB_H / sh, 1.0 if max(sw, sh) > 64 else 64 / max(sw, sh))
                cr.save(); cr.translate(x + (THUMB_W - sw * k) / 2, y + (THUMB_H - sh * k) / 2); cr.scale(k, k)
                cr.set_source_surface(s, 0, 0); cr.paint_with_alpha(.6 if win.is_minimized() else 1); cr.restore()
            cr.set_source_rgb(*((.92, .93, .96) if night else (.08, .09, .13)))
            lay.set_text(win.get_name(), -1); cr.move_to(x, y + THUMB_H + 3); PangoCairo.show_layout(cr, lay)
        return True


def rounded(cr, x, y, w, h, r):
    cr.new_sub_path()
    for cx, cy, a in ((x + w - r, y + r, -1.5708), (x + w - r, y + h - r, 0), (x + r, y + h - r, 1.5708), (x + r, y + r, 3.1416)): cr.arc(cx, cy, r, a, a + 1.5708)
    cr.close_path()


def ask(windows):
    """Have the window manager take the pictures anew; those of minimized windows stay as they were."""
    for w in windows:
        if not w.is_minimized(): x11.message(w.get_xid(), "_CHEETAH_THUMBNAIL", 0)
