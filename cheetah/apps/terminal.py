"""Terminal, with tabs.

cheetah-terminal [--new-window] [--cwd DIR] [-e COMMAND LINE | -x PROGRAM ARGS…]"""
import os
import re
import shlex
import signal

import gi
gi.require_version("Vte", "2.91")
from gi.repository import Vte                                       # noqa: E402

from ..config import conf                                           # noqa: E402
from ..docapp import takes_files                                    # noqa: E402
from ..ui import HELP, App, Gdk, Gio, GLib, Gtk, Pango, Window, alert, hbox, label, real_font, run, scrolled, vbox  # noqa: E402

PALETTES = {
    "Basic": ("#000000", "#ffffff"), "Pro": ("#f2f2f2", "#14171c"), "Paper": ("#2e2a24", "#f8f2dc"), "Green Screen": ("#33ff66", "#0a140c"), "Aqua": ("#ffffff", "#1c3f77"),
}
ANSI = ("#000000", "#b21818", "#18a018", "#a86a00", "#1f4fc4", "#a020a8", "#148c9c", "#b8b8b8", "#606060", "#ee3b3b", "#2fc82f", "#e0b000", "#4a80ff", "#d850e0", "#28bccc", "#ffffff")
URL = r"(?:https?|ftp|file)://[^\s<>\"'`]+[^\s<>\"'`.,;:!?)\]}]"


def rgba(s): c = Gdk.RGBA(); c.parse(s); return c


class Tab(Gtk.Box):
    def __init__(self, win, argv=None, cwd=None):
        super().__init__()
        self.win, self.pid, self.argv = win, 0, argv
        self.vte = v = Vte.Terminal(allow_hyperlink=True, scroll_on_output=False, scroll_on_keystroke=True)
        v.set_mouse_autohide(True)
        self.dress()
        self.url = v.match_add_regex(Vte.Regex.new_for_match(URL, -1, 0x00000400), 0)
        v.match_set_cursor_name(self.url, "pointer")
        bar = self.bar = Gtk.Scrollbar(orientation=Gtk.Orientation.VERTICAL, adjustment=v.get_vadjustment()); bar.set_margin_bottom(15)
        v.get_vadjustment().connect("changed", lambda a: bar.set_sensitive(a.get_upper() > a.get_page_size()))
        self.pack_start(v, True, True, 0); self.pack_start(bar, False, False, 0)
        self.title = label(self.program(), ellipsize=Pango.EllipsizeMode.MIDDLE, width_chars=12)
        shut = Gtk.Button.new_from_icon_name("window-close-symbolic", Gtk.IconSize.MENU); shut.get_style_context().add_class("flat"); shut.set_relief(Gtk.ReliefStyle.NONE)
        shut.connect("clicked", lambda b: self.win.close_tab(self))
        self.head = hbox(self.title, shut, spacing=2); self.head.show_all()
        v.connect("child-exited", self.exited)
        v.connect("window-title-changed", lambda *a: self.retitle())
        v.connect("current-directory-uri-changed", lambda *a: self.retitle())
        v.connect("selection-changed", lambda *a: win.update())
        v.connect("button-press-event", self.press)
        v.connect("char-size-changed", lambda *a: win.hints())
        v.connect("bell", lambda *a: win.set_urgency_hint(not win.is_active()))
        takes_files(v, lambda ps: self.feed(" ".join(shlex.quote(p) for p in ps) + " "))
        shell = Vte.get_user_shell() or "/bin/sh"
        env = ["TERM=xterm-256color", "COLORTERM=truecolor", "TERM_PROGRAM=Cheetah"]
        v.spawn_async(Vte.PtyFlags.DEFAULT, cwd if cwd and os.path.isdir(cwd) else GLib.get_home_dir(), argv or [shell], env, GLib.SpawnFlags.SEARCH_PATH, None, None, -1, None, self.spawned)
        self.show_all()

    def spawned(self, v, pid, err, *a):
        if err: self.vte.feed(("\r\nThe program could not be started: %s\r\n" % err.message).encode())
        else: self.pid = pid

    def feed(self, text): self.vte.feed_child(text.encode())

    def dress(self):
        g = lambda k: conf.get("terminal", k)
        v = self.vte
        v.set_font(Pango.FontDescription(g("font")))
        bg = rgba(g("background")); bg.alpha = max(.3, min(1, g("opacity")))
        v.set_colors(rgba(g("foreground")), bg, [rgba(c) for c in ANSI])
        v.set_color_cursor(None); v.set_bold_is_bright(False)
        v.set_scrollback_lines(g("scrollback")); v.set_audible_bell(g("bell"))
        v.set_cursor_shape({"block": Vte.CursorShape.BLOCK, "beam": Vte.CursorShape.IBEAM, "underline": Vte.CursorShape.UNDERLINE}.get(g("cursor"), Vte.CursorShape.BLOCK))

    def busy(self):
        """The name of the program running in front of the shell, if any."""
        p = self.vte.get_pty()
        if not p or self.pid <= 0: return None
        try: fg = os.tcgetpgrp(p.get_fd())
        except OSError: return None
        if fg <= 0 or fg == self.pid: return None
        try:
            with open("/proc/%d/comm" % fg) as f: return f.read().strip()
        except OSError: return None

    def cwd(self):
        u = self.vte.get_current_directory_uri()
        if u:
            try: return GLib.filename_from_uri(u)[0]
            except GLib.Error: pass
        try: return os.readlink("/proc/%d/cwd" % self.pid)
        except OSError: return None

    def program(self): return os.path.basename(self.argv[0] if self.argv else Vte.get_user_shell() or "Terminal")

    def retitle(self):
        t = self.vte.get_window_title() or self.program()
        self.title.set_text(t); self.win.retitle()

    def exited(self, v, status):
        self.pid = 0
        if self.argv and status: v.feed(b"\r\n[The program ended. Close this window when you are done.]\r\n"); return
        self.win.remove_tab(self)

    def press(self, v, e):
        link = v.hyperlink_check_event(e) or v.match_check_event(e)[0]
        if e.button == 1 and e.state & Gdk.ModifierType.CONTROL_MASK and link: self.open_link(link); return True
        if e.button != 3: return False
        m = Gtk.Menu()
        rows = ([("Open Link", lambda: self.open_link(link)), ("Copy Link", lambda: Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD).set_text(link, -1)), None] if link else []) + [("Copy", self.win.act_copy), ("Paste", self.win.act_paste), ("Select All", self.win.act_select_all), None,
                                                                                                                                                                               ("New Tab", self.win.act_new_tab), ("Open Folder in Finder", lambda: self.show_folder())]
        for r in rows:
            if r is None: m.append(Gtk.SeparatorMenuItem()); continue
            i = Gtk.MenuItem(label=r[0]); i.connect("activate", lambda w, fn=r[1]: fn()); m.append(i)
            if r[0] == "Copy": i.set_sensitive(v.get_has_selection())
        m.show_all(); m.attach_to_widget(v, None); m.popup_at_pointer(e)
        return True

    def open_link(self, u):
        try: Gtk.show_uri_on_window(self.win, u, Gtk.get_current_event_time())
        except GLib.Error as e: alert(self.win, "The link could not be opened.", e.message)

    def show_folder(self):
        from ..ui import spawn
        spawn("cheetah-finder", self.cwd() or GLib.get_home_dir())


class TerminalWindow(Window):
    def __init__(self, app, argv=None, cwd=None):
        super().__init__(app, "Terminal")
        self.set_visual(self.get_screen().get_rgba_visual() or self.get_screen().get_system_visual())
        self.head = 0
        self.nb = Gtk.Notebook(show_border=False, scrollable=True, show_tabs=False)
        self.nb.connect("switch-page", lambda *a: GLib.idle_add(self.switched))
        self.nb.connect("page-added", self.pages); self.nb.connect("page-removed", self.pages); self.nb.connect("page-reordered", self.pages)
        self.box.pack_start(self.nb, True, True, 0)
        self.connect("key-press-event", self.keys); self.nb.connect("size-allocate", lambda *a: self.retitle())
        for n in range(1, 10):
            a = Gio.SimpleAction.new("tab-%d" % n, None); a.connect("activate", lambda a, p, n=n: self.nb.set_current_page(n - 1)); self.add_action(a)
        self.worn = self.look(); conf.watch(self.dress)
        self.connect("destroy", lambda *a: conf.unwatch(self.dress))
        self.open_tab(argv, cwd)
        v = self.tab().vte
        self.show_all()
        v.set_size(conf.get("terminal", "columns"), conf.get("terminal", "rows"))
        self.hints()
        v.grab_focus()

    def tab(self): return self.nb.get_nth_page(self.nb.get_current_page())
    def tabs(self): return [self.nb.get_nth_page(i) for i in range(self.nb.get_n_pages())]

    def look(self): return [conf.get("terminal", k) for k in ("font", "foreground", "background", "opacity", "scrollback", "bell", "cursor")]

    def dress(self):
        """Some setting changed. Most are not about the Terminal."""
        now = self.look()
        if now == self.worn: return
        self.worn = now
        for t in self.tabs(): t.dress()
        self.hints()

    def hints(self):
        """Resize by whole characters."""
        t = self.tab()
        if not t: return
        g = Gdk.Geometry()
        g.width_inc, g.height_inc = max(1, t.vte.get_char_width()), max(1, t.vte.get_char_height())
        pad = t.vte.get_style_context().get_padding(t.vte.get_state_flags())
        g.base_width, g.base_height = pad.left + pad.right + t.bar.get_preferred_width()[1], pad.top + pad.bottom + self.head
        g.min_width, g.min_height = g.base_width + g.width_inc * 20, g.base_height + g.height_inc * 4
        self.set_geometry_hints(None, g, Gdk.WindowHints.RESIZE_INC | Gdk.WindowHints.MIN_SIZE | Gdk.WindowHints.BASE_SIZE)

    def open_tab(self, argv=None, cwd=None):
        t = Tab(self, argv, cwd)
        n = self.nb.append_page(t, t.head)
        self.nb.set_tab_reorderable(t, True); self.nb.child_set_property(t, "tab-expand", True)
        self.nb.set_current_page(n)
        t.vte.grab_focus()

    def pages(self, *a):
        n = self.nb.get_n_pages()
        if self.nb.get_show_tabs() != (n > 1): self.nb.set_show_tabs(n > 1); GLib.idle_add(self.make_room)
        self.hints()

    def make_room(self):
        """The window grows by the height of the tabs, so that no lines are lost to them."""
        t = self.tab()
        if not t or not self.get_mapped(): return False
        was, self.head = self.head, self.nb.get_preferred_height()[1] - max(x.get_preferred_height()[1] for x in self.tabs())
        self.hints()
        if not self.is_maximized(): w, h = self.get_size(); self.resize(w, h + self.head - was)
        return False

    def switched(self): self.retitle(); self.update(); self.tab() and self.tab().vte.grab_focus(); return False

    def remove_tab(self, t):
        n = self.nb.page_num(t)
        if n >= 0: self.nb.remove_page(n)
        if self.nb.get_n_pages() == 0: self.destroy()

    def close_tab(self, t):
        what = t.busy()
        if not what: t.pid > 0 and self.hangup(t); self.remove_tab(t); return
        alert(self, "Close this tab?", "“%s” is still running in it and will be ended." % what, ("Cancel", "Close"), lambda b: (self.hangup(t), self.remove_tab(t)) if b == "Close" else None)

    def hangup(self, t):
        try: os.kill(t.pid, signal.SIGHUP)
        except OSError: pass

    def retitle(self):
        """What runs, and the size in characters, as on the Mac."""
        t = self.tab()
        name = t and "%s — %d×%d" % (t.title.get_text(), t.vte.get_column_count(), t.vte.get_row_count())
        if t and name != self.get_title(): self.set_title(name)

    def update(self):
        t = self.tab()
        if t: self.enable("copy", t.vte.get_has_selection())

    def on_close(self):
        self.quit_pending = False
        busy = [b for b in (t.busy() for t in self.tabs()) if b]
        if not busy: return False
        self.quit_pending = True

        def go(b):
            self.quit_pending = False
            if b == "Close": self.destroy()
        alert(self, "Do you want to close this window?", "Closing it ends what is running: " + ", ".join(sorted(set(busy))), ("Cancel", "Close"), go)
        return True

    def keys(self, w, e):
        """The usual terminal shortcuts keep working beside the menu ones."""
        k, m = Gdk.keyval_name(Gdk.keyval_to_lower(e.keyval)), e.state & Gtk.accelerator_get_default_mod_mask()
        C, S = Gdk.ModifierType.CONTROL_MASK, Gdk.ModifierType.SHIFT_MASK
        if m == C and k in ("Page_Up", "Page_Down"): (self.nb.prev_page if k == "Page_Up" else self.nb.next_page)(); return True
        if m == S and k == "Insert": self.act_paste(); return True
        return False

    # --- actions
    def act_new_tab(self): self.open_tab(cwd=self.tab().cwd())
    def act_close_tab(self): self.close_tab(self.tab())
    def act_copy(self): self.tab().vte.copy_clipboard_format(Vte.Format.TEXT)
    def act_paste(self): self.tab().vte.paste_clipboard()
    def act_select_all(self): self.tab().vte.select_all()
    def act_clear(self): self.tab().vte.reset(True, True); self.tab().feed("\x0c")
    def act_next_tab(self): self.nb.set_current_page((self.nb.get_current_page() + 1) % self.nb.get_n_pages())
    def act_previous_tab(self): self.nb.set_current_page((self.nb.get_current_page() - 1) % self.nb.get_n_pages())
    def zoom(self, k): v = self.tab().vte; v.set_font_scale(max(.4, min(4, v.get_font_scale() * k)) if k else 1); self.hints()
    def act_bigger(self): self.zoom(1.1)
    def act_smaller(self): self.zoom(1 / 1.1)
    def act_normal_size(self): self.zoom(0)

    def act_find(self):
        e = Gtk.SearchEntry(activates_default=True, text=getattr(self, "last", ""))

        def go(b):
            t = e.get_text(); self.last = t
            if b == "Find" and t:
                self.tab().vte.search_set_regex(Vte.Regex.new_for_search(re.escape(t), -1, 0x00000400 | 0x00000008), 0); self.tab().vte.search_set_wrap_around(True); self.act_find_previous()
        alert(self, "Find in this window:", "Searches upwards from the newest line.", ("Cancel", "Find"), go, icon="system-search", extra=e); e.grab_focus()
    def act_find_previous(self): self.tab().vte.search_find_previous() or self.error_bell()
    def act_find_next(self): self.tab().vte.search_find_next() or self.error_bell()


class Terminal(App):
    ident, name, icon, blurb = "org.cheetah.Terminal", "Terminal", "cheetah-terminal", "The command line, in a window."
    help_topic = "apps"
    has_preferences = True

    def __init__(self):
        super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)
        self.prefs = None

    def menus(self):
        S = "<Primary><Shift>"
        return [("Shell", [("New Window", "app.new", S + "n"), ("New Tab", "win.new-tab", S + "t"), None, ("Close Tab", "win.close-tab", S + "w"), ("Close Window", "win.close", S + "q")]),
                ("Edit", [("Copy", "win.copy", S + "c"), ("Paste", "win.paste", S + "v"), ("Select All", "win.select-all", S + "a"), None, ("Find…", "win.find", S + "f"), ("Find Next", "win.find-next", S + "g"), ("Find Previous", "win.find-previous", S + "h"), None, ("Clear", "win.clear", S + "k")]),
                ("View", [("Bigger", "win.bigger", "<Primary>plus"), ("Smaller", "win.smaller", "<Primary>minus"), ("Normal Size", "win.normal-size", "<Primary>0")]),
                ("Window", [("Minimize", "win.minimize", "<Super>m"), ("Zoom", "win.zoom"), None, ("Next Tab", "win.next-tab"), ("Previous Tab", "win.previous-tab"), None, ("Bring All to Front", "app.front")]), HELP]

    def do_startup(self):
        App.do_startup(self)
        self.set_accels_for_action("app.quit", [])                  # Ctrl+Q belongs to the programs inside
        self.set_accels_for_action("win.bigger", ["<Primary>plus", "<Primary>equal"])
        for n in range(1, 10): self.set_accels_for_action("win.tab-%d" % n, ["<Alt>%d" % n])

    def do_command_line(self, cl):
        a, argv, cwd, new = cl.get_arguments()[1:], None, cl.get_cwd(), False
        while a:
            o = a.pop(0)
            if o in ("-e", "--command") and a: argv = ["/bin/sh", "-c", a.pop(0) if len(a) == 1 else " ".join(shlex.quote(x) for x in a)]; a = []
            elif o in ("-x", "--execute", "--") and a: argv, a = a, []
            elif o in ("--cwd", "--working-directory") and a: cwd = os.path.join(cwd or "/", os.path.expanduser(a.pop(0))); new = True
            elif o.startswith("--working-directory="): cwd = o.split("=", 1)[1]; new = True
            elif o == "--new-window": new = True
        if argv or new or not self.get_windows(): TerminalWindow(self, argv, cwd).present_with_time(Gtk.get_current_event_time())
        else: self.get_windows()[0].present_with_time(Gtk.get_current_event_time())
        return 0

    def act_new(self):
        w = self.get_active_window()
        TerminalWindow(self, cwd=w.tab().cwd() if isinstance(w, TerminalWindow) and w.tab() else None).present_with_time(Gtk.get_current_event_time())

    def act_preferences(self):
        if self.prefs: self.prefs.present(); return
        w = self.prefs = Gtk.Window(title="Terminal Preferences", resizable=False)
        self.add_window(w)
        g = Gtk.Grid(column_spacing=10, row_spacing=10)
        put = lambda n, t, x: (g.attach(label(t, x=1), 0, n, 1, 1), g.attach(x, 1, n, 1, 1))
        s = lambda k, v: conf.set("terminal", k, v)
        look = Gtk.ComboBoxText()
        for n in PALETTES: look.append(n, n)
        look.append("", "Custom")
        now = conf.get("terminal", "foreground"), conf.get("terminal", "background")
        look.set_active_id(next((n for n, c in PALETTES.items() if c == now), ""))
        font = Gtk.FontButton(font=real_font(conf.get("terminal", "font"))); font.connect("font-set", lambda b: s("font", b.get_font()))
        font.set_filter_func(lambda fam, face: fam.is_monospace())
        fg, bg = Gtk.ColorButton(rgba=rgba(now[0])), Gtk.ColorButton(rgba=rgba(now[1]))
        hexa = lambda c: "#%02x%02x%02x" % tuple(round(v * 255) for v in (c.red, c.green, c.blue))
        for b, k in ((fg, "foreground"), (bg, "background")): b.connect("color-set", lambda b, k=k: (s(k, hexa(b.get_rgba())), look.set_active_id("")))

        def pick(c):
            p = PALETTES.get(c.get_active_id())
            if p: conf.set_many("terminal", dict(foreground=p[0], background=p[1])); fg.set_rgba(rgba(p[0])); bg.set_rgba(rgba(p[1]))
        look.connect("changed", pick)
        op = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 30, 100, 1); op.set_value(conf.get("terminal", "opacity") * 100); op.set_draw_value(False); op.connect("value-changed", lambda x: s("opacity", round(x.get_value() / 100, 2)))
        cur = Gtk.ComboBoxText(); [cur.append(k, t) for k, t in (("block", "Block"), ("beam", "Vertical Bar"), ("underline", "Underline"))]; cur.set_active_id(conf.get("terminal", "cursor")); cur.connect("changed", lambda c: s("cursor", c.get_active_id()))
        spin = lambda k, a, b, st=1: self._spin(k, a, b, st, s)
        bell = Gtk.CheckButton(label="Audible bell", active=conf.get("terminal", "bell")); bell.connect("toggled", lambda b: s("bell", b.get_active()))
        for n, (t, x) in enumerate((("Color scheme:", look), ("Font:", font), ("Text color:", hbox(fg, label("Background:"), bg)), ("Opacity:", op), ("Cursor:", cur), ("New windows:", hbox(spin("columns", 20, 400), label("columns"), spin("rows", 4, 200), label("rows"))),
                                    ("Remember:", hbox(spin("scrollback", 0, 1000000, 1000), label("lines"))), ("", bell))): put(n, t, x)
        g.set_border_width(20); w.add(g)
        w.connect("destroy", lambda *a: setattr(self, "prefs", None)); w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True))
        w.show_all()

    def _spin(self, k, a, b, st, s):
        x = Gtk.SpinButton.new_with_range(a, b, st); x.set_value(conf.get("terminal", k)); x.connect("value-changed", lambda w: s(k, int(w.get_value()))); return x


def main(): run(Terminal())


if __name__ == "__main__": main()
