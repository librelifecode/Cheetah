"""Characters: find a character or an emoji and put it where you were typing."""
import gi
gi.require_version("Wnck", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import PangoCairo  # noqa: E402

from .. import glyphs, x11
from ..config import conf
from ..shell.clipboard import TERMINALS
from ..ui import HELP, WINDOW, App, Gdk, GLib, Gtk, Pango, Window, accent_rgb, button, dark, hbox, label, run, scrolled, vbox

CELL = 42
RECENT = "Recently Used"


class Grid(Gtk.DrawingArea):
    """The glyphs, painted as they come into view; thousands of widgets would be slow."""

    def __init__(self, choose, insert, font):
        super().__init__(can_focus=True)
        self.choose, self.insert, self.items, self.texts, self.sel, self.cols, self.empty = choose, insert, [], [], 0, 8, ""
        self.layout = self.create_pango_layout("")
        self.layout.set_font_description(Pango.FontDescription(font))
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.connect("draw", self.draw)
        self.connect("size-allocate", lambda w, a: self.fit(a.width))
        self.connect("button-press-event", self.click)
        self.connect("key-press-event", self.key)

    def show(self, items, tone, empty):
        self.items, self.texts, self.empty, self.sel = items, [i.text(tone) for i in items], empty, 0
        self.fit(self.get_allocated_width())
        self.queue_draw()
        self.choose()

    def fit(self, width):
        self.cols = max(1, width // CELL)
        h = -(-len(self.items) // self.cols) * CELL
        if self.get_size_request()[1] != h: self.set_size_request(CELL * 6, h)

    def draw(self, w, cr):
        width = w.get_allocated_width()
        cr.set_source_rgb(*((.13, .13, .14) if dark() else (1, 1, 1))); cr.paint()
        ink = (.90, .90, .92) if dark() else (.08, .08, .1)
        if not self.items:
            self.layout_text(cr, self.empty, width / 2, 40, ink, "Sans 11")
            return
        _, y0, _, y1 = cr.clip_extents()
        for n in range(int(y0 // CELL) * self.cols, min(len(self.items), (int(y1 // CELL) + 1) * self.cols)):
            x, y = (n % self.cols) * CELL, (n // self.cols) * CELL
            if n == self.sel:
                cr.set_source_rgba(*accent_rgb(), .9 if w.has_focus() else .4)
                cr.rectangle(x + 2, y + 2, CELL - 4, CELL - 4); cr.fill()
            cr.set_source_rgb(*((1, 1, 1) if n == self.sel and w.has_focus() else ink))
            self.layout.set_text(self.texts[n], -1)
            lw, lh = self.layout.get_pixel_size()
            cr.move_to(x + (CELL - lw) / 2, y + (CELL - lh) / 2)
            PangoCairo.show_layout(cr, self.layout)

    def layout_text(self, cr, text, x, y, ink, font):
        l = self.create_pango_layout(text)
        l.set_font_description(Pango.FontDescription(font))
        cr.set_source_rgba(*ink, .6); cr.move_to(x - l.get_pixel_size()[0] / 2, y); PangoCairo.show_layout(cr, l)

    def select(self, n):
        if not self.items: return
        self.sel = max(0, min(n, len(self.items) - 1))
        adj = self.get_ancestor(Gtk.ScrolledWindow).get_vadjustment()
        y = self.sel // self.cols * CELL
        adj.clamp_page(y, y + CELL)
        self.queue_draw()
        self.choose()

    def click(self, w, e):
        if e.button != 1: return False
        self.grab_focus()
        col, n = int(e.x // CELL), int(e.y // CELL) * self.cols + int(e.x // CELL)
        if col >= self.cols or n >= len(self.items): return True
        if e.type == Gdk.EventType.BUTTON_PRESS: self.select(n)
        elif e.type == Gdk.EventType._2BUTTON_PRESS: self.insert()
        return True

    def key(self, w, e):
        k = e.keyval
        if e.state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.MOD1_MASK): return False
        step = {Gdk.KEY_Left: -1, Gdk.KEY_Right: 1, Gdk.KEY_Up: -self.cols, Gdk.KEY_Down: self.cols,
                Gdk.KEY_Page_Up: -self.cols * 6, Gdk.KEY_Page_Down: self.cols * 6}.get(k)
        if step is not None: self.select(self.sel + step)
        elif k == Gdk.KEY_Home: self.select(0)
        elif k == Gdk.KEY_End: self.select(len(self.items))
        elif k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter): self.insert()
        else: return False
        return True


def x11_time(win):
    """The server's time now; a window manager ignores a request that carries none."""
    from gi.repository import GdkX11
    return GdkX11.x11_get_server_time(win.get_window()) if win.get_window() else Gdk.CURRENT_TIME


class Picker(Window):
    def __init__(self, app):
        self.states = app.states                  # before the actions are made
        super().__init__(app, "Characters", 640, 470)
        self.lib, self.known, self.cat, self.target, self.screen, self.later = glyphs.Library(), {}, None, None, None, 0
        self.board = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)
        self.probe = self.create_pango_layout("")

        self.search = Gtk.SearchEntry(placeholder_text="Search by name or keyword")
        self.search.connect("search-changed", lambda *a: self.fill())
        self.search.connect("activate", lambda *a: self.insert())
        self.search.connect("key-press-event", self.search_key)
        self.cats = Gtk.ListBox()
        self.cats.connect("row-selected", self.picked_category)
        self.grid = Grid(self.chosen, self.insert, "Sans 19")
        side = scrolled(self.cats, h=Gtk.PolicyType.NEVER)
        side.set_size_request(160, -1)
        right = scrolled(self.grid, h=Gtk.PolicyType.NEVER)
        middle = hbox(side, Gtk.Separator(orientation=Gtk.Orientation.VERTICAL), (right,), spacing=0)

        self.big = Gtk.Label(); self.big.set_size_request(72, 64)
        attrs = Pango.AttrList(); attrs.insert(Pango.attr_font_desc_new(Pango.FontDescription("Sans 36"))); self.big.set_attributes(attrs)
        self.name = label("", "aqua-strong"); self.code = label("", "aqua-small", select=True); self.status = label("", "aqua-small", "dim-label")
        for l in (self.name, self.code, self.status): l.set_ellipsize(Pango.EllipsizeMode.END)
        self.code.set_can_focus(False)
        self.copy_button = button("Copy", self.copy, width=72)
        self.insert_button = button("Insert", self.insert, True, width=72)
        for b in (self.copy_button, self.insert_button): b.set_valign(Gtk.Align.CENTER)
        bottom = hbox(self.big, (vbox(self.name, self.code, self.status, spacing=1, valign=Gtk.Align.CENTER),), self.copy_button, self.insert_button)
        bottom.set_margin_start(10); bottom.set_margin_end(18); bottom.set_margin_top(6); bottom.set_margin_bottom(10)
        top = vbox(self.search, margin=8)
        for w, grow in ((top, False), (Gtk.Separator(), False), (middle, True), (Gtk.Separator(), False), (bottom, False)):
            self.box.pack_start(w, grow, grow, 0)

        for n in [RECENT] + self.lib.categories():
            row = Gtk.ListBoxRow(); row.cat = n
            row.add(label(n.replace("Emoji Symbols", "Symbol Emoji"), xpad=8, ypad=3))
            self.cats.add(row)
        self.connect("key-press-event", self.key)
        self.watch()
        self.show_all()
        rows = self.cats.get_children()
        self.cats.select_row(rows[0] if glyphs.recent_list(conf.get("characters", "recent")) or len(rows) < 2 else rows[1])
        self.search.grab_focus()

    # --- the window that was in front, which Insert types into
    def watch(self):
        try:
            from gi.repository import Wnck
            self.screen = Wnck.Screen.get_default()
            if not self.screen: return
            self.screen.force_update()
            self.note(self.screen.get_active_window() or self.screen.get_previously_active_window())
            if not self.target:
                for w in reversed(self.screen.get_windows_stacked()):
                    if self.note(w): break
            handler = self.screen.connect("active-window-changed", lambda s, old: (self.note(s.get_active_window()) or self.note(old)))
            closed = self.screen.connect("window-closed", self.gone)
            self.connect("destroy", lambda *a: (self.screen.disconnect(handler), self.screen.disconnect(closed)))
        except (ImportError, ValueError): self.screen = None

    def note(self, w):
        import os
        from gi.repository import Wnck
        if not w or w.get_pid() == os.getpid() or w.get_window_type() not in (Wnck.WindowType.NORMAL, Wnck.WindowType.DIALOG, Wnck.WindowType.UTILITY): return False
        self.target = w
        return True

    def gone(self, screen, w):
        if w == self.target: self.target = None

    # --- what is shown
    def drawable(self, text):
        """Whether some installed font has it."""
        ok = self.known.get(text)
        if ok is None:
            self.probe.set_text(text, -1)
            ok = self.known[text] = self.probe.get_unknown_glyphs_count() == 0
        return ok

    def picked_category(self, box, row):
        if not row: return
        self.cat = row.cat
        if self.search.get_text(): self.search.set_text("")
        self.fill()

    def fill(self):
        q = self.search.get_text().strip()
        if q:
            items, empty = self.lib.search(q), "Nothing is called that."
        elif self.cat == RECENT:
            items = [self.lib.find(g) for g in glyphs.recent_list(conf.get("characters", "recent"))]
            texts = glyphs.recent_list(conf.get("characters", "recent"))
            items = [glyphs.Item(map(ord, t), i.name, i.words, i.group) for t, i in zip(texts, items)]      # in the tone it was used in
            empty = "What you copy or insert appears here."
        else:
            items, empty = self.lib.items(self.cat), "No installed font can draw these."
        tone = self.tone()
        self.grid.show([i for i in items if self.drawable(i.text(tone))], tone, empty)
        self.grid.get_ancestor(Gtk.ScrolledWindow).get_vadjustment().set_value(0)

    def tone(self): return max(0, min(5, conf.get("characters", "tone")))

    def glyph(self):
        g = self.grid
        return g.texts[g.sel] if g.sel < len(g.texts) else ""

    def chosen(self):
        t = self.glyph()
        self.big.set_text(t)
        self.name.set_text(self.grid.items[self.grid.sel].name.capitalize() if t else "")
        self.code.set_text(glyphs.codepoints(t))
        self.status.set_text("")
        self.copy_button.set_sensitive(bool(t)); self.insert_button.set_sensitive(bool(t))

    def used(self, t): conf.set("characters", "recent", glyphs.recent_add(conf.get("characters", "recent"), t))

    def put(self, t):
        if self.later: GLib.source_remove(self.later); self.later = 0
        self.board.set_text(t, -1)

    def copy(self):
        t = self.glyph()
        if not t: return
        self.put(t); self.used(t)
        self.status.set_text("Copied to the Clipboard.")

    def insert(self):
        t, w = self.glyph(), self.target
        if not t: return
        if not conf.get("characters", "paste") or not w:
            self.copy()
            self.status.set_text("Copied. Press Ctrl+V where you want it.")
            return
        self.used(t)

        def have_old(board, old):
            self.put(t)
            xid = w.get_xid()
            w.activate(Gtk.get_current_event_time() or x11_time(self))
            name = (w.get_class_group_name() or "").lower()
            combo = ("Control_L", "Shift_L", "v") if any(n in name for n in TERMINALS) else ("Control_L", "v")
            tries = [0]

            def paste():
                tries[0] += 1
                if (x11.get(x11.root, "_NET_ACTIVE_WINDOW") or [0])[0] == xid:
                    GLib.timeout_add(80, press)
                    return False
                if tries[0] < 25: return True
                self.status.set_text("Copied. Press Ctrl+V where you want it.")
                return False

            def press():
                if not x11.press(*combo): self.status.set_text("Copied. Press Ctrl+V where you want it.")
                elif old: self.later = GLib.timeout_add(700, restore)
                return False

            def restore():
                self.later = 0
                board.set_text(old, -1)
                return False
            GLib.timeout_add(40, paste)
        self.status.set_text("")
        self.board.request_text(have_old)

    # --- keys and menus
    def search_key(self, w, e):
        if e.keyval == Gdk.KEY_Down: self.grid.grab_focus(); self.grid.queue_draw(); return True
        return False

    def key(self, w, e):
        if e.keyval == Gdk.KEY_Escape: self.destroy(); return True
        return False

    def act_copy(self):
        f = self.get_focus()
        if isinstance(f, Gtk.Editable) and f.get_selection_bounds(): f.copy_clipboard()
        else: self.copy()

    def act_insert(self): self.insert()
    def act_find(self): self.search.grab_focus()

    def act_tone(self, value):
        conf.set("characters", "tone", int(value))
        at = self.grid.sel
        self.fill()
        self.grid.select(at)

    def act_clear_recent(self):
        conf.set("characters", "recent", "")
        if self.cat == RECENT: self.fill()


class Characters(App):
    ident, name, icon, blurb = "org.cheetah.Characters", "Characters", "cheetah-characters", "Characters and emoji, ready to type."
    help_topic = "apps"

    def __init__(self):
        self.states = {"tone": str(max(0, min(5, conf.get("characters", "tone"))))}
        super().__init__()

    def menus(self):
        return [("File", [("Insert", "win.insert", "<Primary>Return"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a"),
                          None, ("Find", "win.find", "<Primary>f"), None, ("Clear Recently Used", "win.clear-recent")]),
                ("View", [("Skin Tone", [(n, "win.tone::%d" % i) for i, n in enumerate(glyphs.TONES)])]),
                WINDOW, HELP]

    def do_activate(self): (self.get_windows() or [Picker(self)])[0].present()


def main(): run(Characters())


if __name__ == "__main__": main()
