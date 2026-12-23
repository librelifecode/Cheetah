"""Key Caps: what every key types, with and without Shift and AltGr."""
import cairo

from ..ui import EDIT_PLAIN, HELP, WINDOW, App, Gdk, GLib, Gtk, Window, accent_rgb, rounded, run, spawn, vbox

U = 34
# rows of (hardware key code, width in keys, fixed label)
ROWS = [
    [(9, 1, "esc"), (0, .6, None)] + [(67 + i, .95, "F%d" % (i + 1)) for i in range(10)] + [(95, .95, "F11"), (96, .95, "F12")],
    [(49, 1, None)] + [(10 + i, 1, None) for i in range(12)] + [(22, 2, "delete")],
    [(23, 1.5, "tab")] + [(24 + i, 1, None) for i in range(12)] + [(51, 1.5, None)],
    [(66, 1.75, "caps lock")] + [(38 + i, 1, None) for i in range(11)] + [(36, 2.25, "return")],
    [(50, 1.25, "shift"), (94, 1, None)] + [(52 + i, 1, None) for i in range(10)] + [(62, 2.75, "shift")],
    [(37, 1.5, "ctrl"), (133, 1.25, "super"), (64, 1.25, "alt"), (65, 6, "space"), (108, 1.25, "alt gr"), (135, 1.25, "menu"), (105, 1.5, "ctrl")]]
MODS = {50: "s", 62: "s", 66: "l", 108: "g", 37: "c", 105: "c", 64: "a", 133: "w"}
DEAD = {"grave": "`", "acute": "´", "circumflex": "^", "tilde": "~", "diaeresis": "¨", "cedilla": "¸", "caron": "ˇ", "abovering": "°", "macron": "¯", "ogonek": "˛", "doubleacute": "˝", "breve": "˘", "abovedot": "˙"}


class Caps(Window):
    def __init__(self, app):
        super().__init__(app, "Key Caps", resizable=False)
        self.map = Gdk.Keymap.get_for_display(Gdk.Display.get_default())
        self.down, self.held, self.group = set(), set(), 0
        self.text = Gtk.Entry(); self.text.set_margin_top(12); self.text.set_margin_start(14); self.text.set_margin_end(14)
        self.keys = Gtk.DrawingArea(); self.keys.set_size_request(int(U * 15) + 28, U * 6 + 34)
        self.keys.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        self.keys.connect("draw", self.draw); self.keys.connect("button-press-event", self.click); self.keys.connect("button-release-event", lambda *a: self.lift())
        self.box.pack_start(vbox(self.text, self.keys, spacing=4), True, True, 0)
        self.connect("key-press-event", self.press); self.connect("key-release-event", self.release)
        self.connect("focus-out-event", lambda *a: (self.down.clear(), self.keys.queue_draw()) and False)
        self.map.connect("keys-changed", lambda *a: self.keys.queue_draw()); self.map.connect("state-changed", lambda *a: self.keys.queue_draw())
        self.show_all(); self.text.grab_focus()

    def state(self):
        h = {MODS[c] for c in self.down if c in MODS} | self.held
        M, st = Gdk.ModifierType, 0
        if "s" in h: st |= M.SHIFT_MASK
        if "g" in h: st |= M.MOD5_MASK
        if self.map.get_caps_lock_state() or "l" in self.held: st |= M.LOCK_MASK
        return M(st)

    def char(self, code):
        ok, val, *_ = self.map.translate_keyboard_state(code, self.state(), self.group)
        if not ok or not val: return "", False
        n = Gdk.keyval_name(val) or ""
        if n.startswith("dead_"): return DEAD.get(n[5:], "◌"), True
        u = Gdk.keyval_to_unicode(val)
        return (chr(u) if u >= 32 and u != 127 else ""), False

    def layout_(self):
        y = 12
        for r, row in enumerate(ROWS):
            x = 14
            for code, w, name in row:
                if code: yield code, name, x, y, w * U, U * (.72 if r == 0 else 1)
                x += w * U
            y += U * (.72 if r == 0 else 1) + (8 if r == 0 else 0)

    def draw(self, w, cr):
        rounded(cr, 6, 4, w.get_allocated_width() - 12, w.get_allocated_height() - 10, 10)
        cr.set_source_rgb(.80, .81, .84); cr.fill_preserve(); cr.set_source_rgb(.55, .56, .6); cr.set_line_width(1); cr.stroke()
        for code, name, x, y, kw, kh in self.layout_():
            on = code in self.down or MODS.get(code) in self.held
            rounded(cr, x + 1.5, y + 1.5, kw - 3, kh - 3, 4)
            g = cairo.LinearGradient(0, y, 0, y + kh)
            a, b = (tuple(min(1, c + .35) for c in accent_rgb()), accent_rgb()) if on else ((1, 1, 1), (.88, .88, .90))
            g.add_color_stop_rgb(0, *a); g.add_color_stop_rgb(1, *b); cr.set_source(g); cr.fill_preserve()
            cr.set_source_rgb(.5, .5, .55); cr.set_line_width(1); cr.stroke()
            t, dead = (name, False) if name else self.char(code)
            if not t: continue
            cr.select_font_face("DejaVu Sans", 0, 0); cr.set_font_size(8.5 if name else 15)
            e = cr.text_extents(t)
            cr.set_source_rgb(*((1, 1, 1) if on else (.85, .35, .05) if dead else (.12, .12, .15)))
            if name: cr.move_to(x + 6, y + kh - 7)
            else: cr.move_to(x + (kw - e.width) / 2 - e.x_bearing, y + kh / 2 + 5)
            cr.show_text(t)

    def press(self, w, e):
        self.down.add(e.hardware_keycode); self.group = e.group; self.keys.queue_draw()
        if e.keyval in (Gdk.KEY_Tab, Gdk.KEY_ISO_Left_Tab): return True
        return False

    def release(self, w, e): self.down.discard(e.hardware_keycode); self.keys.queue_draw(); return False

    def click(self, w, e):
        for code, name, x, y, kw, kh in self.layout_():
            if x <= e.x < x + kw and y <= e.y < y + kh:
                m = MODS.get(code)
                if m: self.held ^= {m}
                else:
                    self.down.add(code)
                    t = {65: " "}.get(code) or ("" if name else self.char(code)[0])
                    if code == 22: self.text.emit("backspace")
                    elif t: self.text.emit("insert-at-cursor", t)
                w.queue_draw()
        return True

    def lift(self): self.down = {c for c in self.down if c in MODS}; self.keys.queue_draw()


class KeyCaps(App):
    ident, name, icon, blurb = "org.cheetah.KeyCaps", "Key Caps", "cheetah-keycaps", "Shows what your keyboard can type."
    help_topic = "apps"
    has_preferences = True

    def menus(self): return [("File", [("Close", "win.close", "<Primary>w")]), EDIT_PLAIN, WINDOW, HELP]
    def act_preferences(self): spawn("cheetah-preferences", "keyboard")
    def do_activate(self): (self.get_windows() or [Caps(self)])[0].present()


def main(): run(KeyCaps())


if __name__ == "__main__": main()
