"""Clock: a round clock that floats on the desktop, or a small digital one."""
import math
import time

import cairo

from ..config import conf
from ..ui import App, Gdk, GLib, Gtk, build_menu, rounded, see_through, spawn, x11, accent_rgb


class Face(Gtk.Window):
    def __init__(self, app):
        super().__init__(title="Clock", decorated=False, resizable=False, app_paintable=True, skip_taskbar_hint=False)
        self.app = app
        app.add_window(self)
        self.stick()
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.SCROLL_MASK)
        see_through(self, self.draw); self.connect("button-press-event", self.press)
        self.connect("realize", lambda w: x11.set_longs(self.get_window().get_xid(), "_CHEETAH_NO_SHADOW", [1]))
        self.connect("configure-event", self.moved); self.connect("destroy", lambda *a: GLib.source_remove(self.tick))
        self.connect("key-press-event", lambda w, e: e.keyval in (Gdk.KEY_w, Gdk.KEY_q) and e.state & Gdk.ModifierType.CONTROL_MASK and self.destroy())
        self.size_()
        x, y = conf.get("clock", "x", -1), conf.get("clock", "y", -1)
        if x >= 0: self.move(x, y)
        self.tick, self.last = 0, None; self.step()
        self.show()

    def size_(self):
        s = conf.get("clock", "size", 160)
        self.digital = conf.get("clock", "digital", False)
        self.set_size_request(s, s if not self.digital else int(s * .42)); self.resize(1, 1)
        self.set_keep_above(conf.get("clock", "above", False))
        self.back = None
        if getattr(self, "tick", 0): GLib.source_remove(self.tick); self.step()
        self.queue_draw()

    def moved(self, w, e):
        self.pos = e.x, e.y
        if not getattr(self, "saver", 0): self.saver = GLib.timeout_add(1200, self.save)
        return False

    def save(self):
        self.saver = 0
        x, y = self.get_position()
        if (x, y) != (conf.get("clock", "x", -1), conf.get("clock", "y", -1)): conf.set_many("clock", dict(x=x, y=y))
        return False

    def step(self):
        t = time.localtime()
        k = t[3:6] if conf.get("clock", "seconds", True) else t[3:5]
        if k != self.last: self.last = k; self.queue_draw()
        ms = 1000 - int(time.time() * 1000) % 1000                    # wake as the second turns; without a second hand every ten are enough
        if not len(k) == 3: ms += (9 - t[5] % 10) * 1000
        self.tick = GLib.timeout_add(ms + 5, self.step)
        return False

    def press(self, w, e):
        if e.button == 1 and e.type == Gdk.EventType.BUTTON_PRESS: self.begin_move_drag(1, int(e.x_root), int(e.y_root), e.time)
        elif e.button == 3:
            m = Gtk.Menu.new_from_model(self.app.options()); m.attach_to_widget(self, None); m.popup_at_pointer(e)
        return True

    def draw(self, w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE); cr.set_source_rgba(0, 0, 0, 0); cr.paint(); cr.set_operator(cairo.OPERATOR_OVER)
        W, H = self.get_allocated_width(), self.get_allocated_height()
        now, sec = time.localtime(), conf.get("clock", "seconds", True)
        if self.digital: return self.lcd(cr, W, H, now, sec)
        if not self.back:                                             # all but the hands is painted once
            self.back = cr.get_target().create_similar(cairo.CONTENT_COLOR_ALPHA, W, H); self.dial(cairo.Context(self.back), W, H)
        cr.set_source_surface(self.back, 0, 0); cr.paint()
        self.hands(cr, W, H, now, sec)

    def dial(self, cr, W, H):
        R = W / 2 - 6
        cr.translate(W / 2, H / 2 - 2)
        g = cairo.RadialGradient(0, 5, R * .8, 0, 5, R + 6)                   # shadow
        g.add_color_stop_rgba(0, 0, 0, 0, .45); g.add_color_stop_rgba(.8, 0, 0, 0, .30); g.add_color_stop_rgba(1, 0, 0, 0, 0)
        cr.set_source(g); cr.arc(0, 5, R + 6, 0, 7); cr.fill()
        g = cairo.LinearGradient(0, -R, 0, R)
        for o, c in ((0, .98), (.45, .72), (.55, .60), (1, .93)): g.add_color_stop_rgb(o, c, c, c + .02)
        cr.set_source(g); cr.arc(0, 0, R, 0, 7); cr.fill_preserve(); cr.set_source_rgb(.45, .45, .48); cr.set_line_width(1); cr.stroke()
        r = R * .88
        g = cairo.RadialGradient(0, -r * .3, r * .1, 0, 0, r)
        g.add_color_stop_rgb(0, 1, 1, 1); g.add_color_stop_rgb(1, .90, .93, .97)
        cr.set_source(g); cr.arc(0, 0, r, 0, 7); cr.fill_preserve(); cr.set_source_rgba(.3, .3, .35, .8); cr.stroke()
        cr.set_source_rgb(.15, .15, .2)
        for k in range(60):
            big = k % 5 == 0
            cr.save(); cr.rotate(k * math.pi / 30); cr.set_line_width(r * (.030 if big else .011)); cr.move_to(0, -r * .95); cr.line_to(0, -r * (.84 if big else .90)); cr.stroke(); cr.restore()
        if W >= 120:
            cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(r * .19)
            for n in range(1, 13):
                a = n * math.pi / 6; e = cr.text_extents(str(n))
                cr.move_to(math.sin(a) * r * .69 - e.width / 2 - e.x_bearing, -math.cos(a) * r * .69 - e.y_bearing - e.height / 2); cr.show_text(str(n))

    def hands(self, cr, W, H, now, sec):
        r = (W / 2 - 6) * .88; cr.translate(W / 2, H / 2 - 2)
        s = now.tm_sec if sec else 0
        cr.set_line_cap(cairo.LINE_CAP_ROUND)

        def hand(turn, length, width, color, tail=.0):
            cr.save(); cr.rotate(turn * 2 * math.pi)
            cr.set_line_width(width * r); cr.translate(1, 2); cr.set_source_rgba(0, 0, 0, .22); cr.move_to(0, tail * r); cr.line_to(0, -length * r); cr.stroke(); cr.translate(-1, -2)
            cr.set_source_rgb(*color); cr.move_to(0, tail * r); cr.line_to(0, -length * r); cr.stroke(); cr.restore()
        hand((now.tm_hour % 12 + now.tm_min / 60) / 12, .50, .062, (.1, .1, .14)); hand((now.tm_min + s / 60) / 60, .76, .044, (.1, .1, .14))
        if sec: hand(s / 60, .80, .016, (.82, .12, .10), .18)
        cr.set_source_rgb(*((.82, .12, .10) if sec else (.1, .1, .14))); cr.arc(0, 0, r * .045, 0, 7); cr.fill()
        g = cairo.LinearGradient(0, -r, 0, 0)                                  # the glass
        g.add_color_stop_rgba(0, 1, 1, 1, .75); g.add_color_stop_rgba(1, 1, 1, 1, .02)
        cr.save(); cr.scale(1, .62); cr.arc(0, -r * .52, r * .80, 0, 7); cr.restore(); cr.set_source(g); cr.fill()

    def lcd(self, cr, W, H, now, sec):
        rounded(cr, 3, 5, W - 6, H - 8, 9); cr.set_source_rgba(0, 0, 0, .28); cr.fill()
        rounded(cr, 3, 2, W - 6, H - 8, 9)
        g = cairo.LinearGradient(0, 0, 0, H)
        for o, c in ((0, (.99, .99, .99)), (.5, (.84, .85, .87)), (1, (.95, .95, .96))): g.add_color_stop_rgb(o, *c)
        cr.set_source(g); cr.fill_preserve(); cr.set_source_rgb(.5, .5, .53); cr.set_line_width(1); cr.stroke()
        rounded(cr, 9, 8, W - 18, H - 20, 5)
        g = cairo.LinearGradient(0, 8, 0, H - 12); g.add_color_stop_rgb(0, .76, .85, .70); g.add_color_stop_rgb(1, .91, .96, .86); cr.set_source(g); cr.fill()
        h24 = conf.get("menubar", "clock_24h")
        t = time.strftime(("%H:%M" if h24 else "%-I:%M") + (":%S" if sec else ""), now)
        cr.select_font_face("DejaVu Sans Mono", 0, 1); cr.set_font_size(H * .5)
        while cr.text_extents("0" * len(t)).x_advance > W - 30: cr.set_font_size(cr.get_font_matrix().xx - 1)
        e = cr.text_extents(t); cr.set_source_rgb(.15, .20, .12); cr.move_to((W - e.width) / 2 - e.x_bearing, 8 + (H - 20 - e.height) / 2 - e.y_bearing); cr.show_text(t)


class Clock(App):
    ident, name, icon, blurb = "org.cheetah.Clock", "Clock", "cheetah-clock", "Tells the time."
    help_topic = "apps"

    @property
    def states(self): return {"seconds": conf.get("clock", "seconds", True), "above": conf.get("clock", "above", False), "face": "digital" if conf.get("clock", "digital", False) else "analog", "size": str(conf.get("clock", "size", 160))}

    def options(self):
        return build_menu([("Analog", "app.face::analog"), ("Digital", "app.face::digital"), None, ("Small", "app.size::96"), ("Medium", "app.size::160"), ("Large", "app.size::240"), None, ("Show Seconds", "app.seconds"), ("Keep in Front", "app.above"), None,
                           ("Date & Time Preferences…", "app.date-time"), None, ("Quit Clock", "app.quit")])

    def menus(self): return [("Clock", self.options())]
    def again(self): [w.size_() for w in self.get_windows() if isinstance(w, Face)]
    def act_seconds(self, on): conf.set("clock", "seconds", on); self.again()
    def act_above(self, on): conf.set("clock", "above", on); self.again()
    def act_face(self, v): conf.set("clock", "digital", v == "digital"); self.again()
    def act_size(self, v): conf.set("clock", "size", int(v)); self.again()
    def act_date_time(self): spawn("cheetah-preferences", "datetime")
    def do_activate(self): (self.get_windows() or [Face(self)])[0].present()


def main():
    from ..ui import run
    run(Clock())


if __name__ == "__main__": main()
