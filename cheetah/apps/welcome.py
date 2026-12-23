"""The welcome window: a short tour, a few choices and the update notes. The session opens it when Cheetah starts."""
from .. import accents, VERSION, data_path, iconthemes
from ..config import conf
from ..ui import App, Gdk, GdkPixbuf, GLib, Gtk, Window, accent, alert, button, css, hbox, label, open_help, rounded, run, scrolled, spawn, themed_icon, vbox

# Other people's work, fetched when the button is pressed and never part of Cheetah
THEME, THEME_NAME, THEME_BY = "https://github.com/B00merang-Artwork/Mac-OS-X-Cheetah", "Mac OS X Cheetah", "B00merang Artwork"
TOUR = (("pref-menubar", "The menu bar", "It belongs to the program in front. The paw at the left leads to System Preferences, recent items and Log Out."),
        ("pref-dock", "The Dock", "Click to open or switch programs. Drag programs, folders and files in to keep them, and drag them off to remove them."),
        ("cheetah-launchpad", "Launchpad", "Press F4 to see every program. Type to search."),
        ("cheetah-sherlock", "Quick search", "Press Super+Space to open a program or file, or to work out a sum. Super is the key with the Windows logo."),
        ("cheetah-finder", "Finder", "Press Super+E for your files, and Space to look at one without opening it."))
WIDTH, HEIGHT = 580, 330
CSS = """
.welcome-tab { padding: 3px 10px; border-radius: 8px; }
.welcome-tab:checked { background-image: none; background-color: alpha(currentColor, .13); }
"""


def notes(path=None):
    """The update notes as [(heading, [change, ...])], the newest first."""
    out = []
    try:
        with open(path or data_path("updates.md"), encoding="utf-8") as f: lines = f.read().splitlines()
    except OSError: return out
    for l in lines:
        if l.startswith("## "): out.append((l[3:].strip(), []))
        elif out and l.startswith("- "): out[-1][1].append(l[2:].strip())
        elif out and out[-1][1] and l.strip(): out[-1][1][-1] += " " + l.strip()
    return out


def first_page(latest, seen):
    """After an update the notes come first; the very first time, the welcome does."""
    return "new" if seen and latest and latest != seen else "welcome"


class Banner(Gtk.DrawingArea):
    """The desktop picture that goes with the accent, with the name on it."""
    def __init__(self):
        super().__init__()
        self.set_size_request(WIDTH, 170); self.connect("draw", self.paint); self.made = None

    def picture(self, k, wide):
        want = accent(), k, wide
        if not self.made or self.made[0] != want:
            try: pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(data_path("wallpapers", accents.get(accent()).picture), wide * k, -1, True)
            except GLib.Error: pb = None
            self.made = want, pb and Gdk.cairo_surface_create_from_pixbuf(pb, k, None), pb.get_height() / k if pb else 0
        return self.made[1:]

    def paint(self, w, cr):
        import cairo
        from gi.repository import PangoCairo
        W, H = w.get_allocated_width(), w.get_allocated_height(); s, tall = self.picture(w.get_scale_factor(), W)
        rounded(cr, 0, 0, W, H, 8); cr.clip()
        cr.set_source_rgb(.18, .36, .62); cr.paint()
        if s: cr.set_source_surface(s, 0, (H - tall) / 2); cr.paint()
        g = cairo.LinearGradient(0, 0, 0, H); g.add_color_stop_rgba(0, 0, 0, 0, .05); g.add_color_stop_rgba(1, 0, 0, 0, .3); cr.set_source(g); cr.paint()
        info = Gtk.IconTheme.get_default().lookup_icon_for_scale("cheetah", 112, w.get_scale_factor(), Gtk.IconLookupFlags.FORCE_SIZE)
        try: icon = info.load_surface(None) if info else None
        except GLib.Error: icon = None
        if icon: cr.set_source_surface(icon, 30, (H - 112) / 2); cr.paint()
        t = w.create_pango_layout("")
        t.set_markup("<span size='24pt' weight='bold'>Welcome to Cheetah</span>\n<span size='11pt'>Version %s</span>" % GLib.markup_escape_text(VERSION))
        y = (H - t.get_pixel_size()[1]) / 2
        for dy, ink in ((1.5, (0, 0, 0, .45)), (0, (1, 1, 1, 1))): cr.move_to(168, y + dy); cr.set_source_rgba(*ink); PangoCairo.show_layout(cr, t)


class Welcome(Window):
    def __init__(self, app):
        super().__init__(app, "Welcome to Cheetah", resizable=False)
        css(CSS)
        self.set_position(Gtk.WindowPosition.CENTER)
        self.fetching, self.syncs, self.busy, self.gone, self.tabs = None, [], False, False, {}
        self.notes = notes()
        bar = self.add_toolbar()
        self.stack = Gtk.Stack(transition_type=Gtk.StackTransitionType.SLIDE_LEFT_RIGHT if conf.get("appearance", "animations") else Gtk.StackTransitionType.NONE)
        for key, icon, title, page in (("welcome", "cheetah", "Welcome", self.hello()), ("tour", "cheetah-help-viewer", "Getting Around", self.tour()),
                                       ("yours", "pref-general", "Make It Yours", self.yours()), ("new", "pref-software", "What's New", self.news())):
            page.set_size_request(WIDTH, HEIGHT); self.stack.add_named(page, key)
            b = Gtk.RadioButton.new_from_widget(next(iter(self.tabs.values()), None)); b.set_mode(False); b.set_relief(Gtk.ReliefStyle.NONE); b.set_can_focus(False)
            b.add(vbox(themed_icon(icon, 32), label(title, x=.5), spacing=2))
            for c in ("big-tool", "welcome-tab"): b.get_style_context().add_class(c)
            b.connect("toggled", lambda b, k=key: b.get_active() and self.show_page(k)); bar.add_widget(b); self.tabs[key] = b
        self.stack.set_margin_start(22); self.stack.set_margin_end(22); self.stack.set_margin_top(18)
        self.box.pack_start(self.stack, True, True, 0)
        self.box.pack_start(Gtk.Separator(margin_top=12), False, False, 0)
        self.startup = Gtk.CheckButton(label="Open this window when Cheetah starts")
        self.bind(lambda: self.startup.set_active(conf.get("welcome", "startup")))
        self.startup.connect("toggled", lambda b: self.put("welcome", "startup", b.get_active()))
        self.next = button("Continue", self.go_on, default=True, width=90)
        foot = hbox(self.startup, None, self.next, margin=12); foot.set_margin_start(10); foot.set_margin_end(10)
        self.box.pack_start(foot, False, False, 0)
        conf.watch(self.sync); self.connect("destroy", self.closed)
        self.connect("key-press-event", lambda w, e: e.keyval == Gdk.KEY_Escape and (self.act_close() or True))
        latest = self.notes[0][0] if self.notes else ""
        self.show_all(); self.select(first_page(latest, conf.get("welcome", "seen"))); self.next.grab_default(); self.next.grab_focus()
        if latest and latest != conf.get("welcome", "seen"): conf.set("welcome", "seen", latest)

    # --- settings
    def bind(self, fn): fn(); self.syncs.append(fn)

    def sync(self):
        """The file changed, perhaps by another program."""
        self.busy = True
        for f in self.syncs: f()
        self.busy = False

    def put(self, group, key, value):
        if not self.busy: conf.set(group, key, value)

    def closed(self, *a):
        self.gone = True; conf.unwatch(self.sync)
        if self.fetching: self.fetching.stop()

    # --- pages
    def select(self, key): self.tabs[key].set_active(True); self.show_page(key)
    def show_page(self, key): self.stack.set_visible_child_name(key); self.next.set_label("Done" if key == list(self.tabs)[-1] else "Continue")

    def go_on(self):
        keys = list(self.tabs); n = keys.index(self.stack.get_visible_child_name()) + 1
        self.select(keys[n]) if n < len(keys) else self.act_close()

    def hello(self):
        return vbox(Banner(), label("Your desktop is ready.", "aqua-strong"),
                    label("The next pages show you around, let you choose how things look, and tell you what is new in this version. You can open this window again at any time from the paw menu.", wrap=True, max_width_chars=78),
                    hbox(button("Cheetah Help", open_help), button("System Preferences…", lambda: spawn("cheetah-preferences")), None), spacing=12)

    def tour(self):
        rows = [hbox(themed_icon(icon, 44), (vbox(label(title, "aqua-strong"), label(text, wrap=True, max_width_chars=68), spacing=1, valign=Gtk.Align.CENTER),), spacing=14) for icon, title, text in TOUR]
        return vbox(*rows, spacing=14)

    def radios(self, key, rows):
        out = []
        for v, t in rows: b = Gtk.RadioButton.new_with_label_from_widget(out[0] if out else None, t); b.v = v; out.append(b)
        self.bind(lambda: [b.set_active(True) for b in out if b.v == conf.get("appearance", key)])
        for b in out: b.connect("toggled", lambda b: b.get_active() and self.put("appearance", key, b.v))
        return hbox(*out, spacing=14)

    def colours(self):
        c = Gtk.ComboBoxText()
        for k, a in accents.ACCENTS.items(): c.append(k, a.title)
        self.bind(lambda: c.set_active_id(conf.get("appearance", "accent")) or c.set_active_id("blue"))
        c.connect("changed", lambda c: self.put("appearance", "accent", c.get_active_id()))
        return hbox(c, None)

    def yours(self):
        pane = lambda text, k: button(text, lambda: spawn("cheetah-preferences", k))
        self.get_theme = button("", self.theme_pressed)
        self.told = label("", "aqua-small", wrap=True, max_width_chars=62); self.told.set_size_request(-1, 34); self.told.set_valign(Gtk.Align.START); self.told.set_yalign(0)
        self.bind(self.show_theme)
        g = Gtk.Grid(column_spacing=14, row_spacing=14, halign=Gtk.Align.CENTER, valign=Gtk.Align.CENTER)
        for n, (text, w) in enumerate((("Look:", self.radios("dark", ((False, "Light"), (True, "Dark")))), ("Colour:", self.colours()),
                                       ("Desktop:", hbox(pane("Desktop Picture…", "desktop"), pane("Dock…", "dock"), pane("Menu Bar…", "menubar"))),
                                       ("Icons:", vbox(hbox(self.get_theme, button("Add Icon Theme…", lambda: spawn("cheetah-preferences", "general", "--add-icon-theme"))), self.told, spacing=6)))):
            l = label(text, "aqua-strong", x=1); l.set_valign(Gtk.Align.START); l.set_margin_top(4 if n > 1 else 0); g.attach(l, 0, n, 1, 1); g.attach(w, 1, n, 1, 1)
        return g

    def news(self):
        v = vbox(spacing=4, margin=14)
        for n, (title, changes) in enumerate(self.notes):
            h = label(title, "aqua-strong"); h.set_margin_top(12 if n else 0); v.pack_start(h, False, False, 0)
            for c in changes:
                dot = label("•"); dot.set_valign(Gtk.Align.START)
                v.pack_start(hbox(dot, (label(c, wrap=True, max_width_chars=70),), spacing=7), False, False, 0)
        if not self.notes: v.pack_start(label("There are no update notes."), False, False, 0)
        return scrolled(v, Gtk.PolicyType.NEVER, frame=True)

    # --- the icon theme
    def theme_now(self):
        """(whether the theme is in use, the id under which it is installed)"""
        owner, name, *_ = iconthemes.parse(THEME); store = iconthemes.store_name(owner, name); now = conf.get("appearance", "icon_theme")
        if iconthemes.store_of(now) == store: return True, now
        return False, next(iter(sorted(iconthemes.installed(store))), None)

    def show_theme(self):
        if self.fetching: return                                 # the button says Stop, and the line how far it is
        used, have = self.theme_now()
        self.get_theme.set_label("Use Cheetah's Own Icons" if used else "Use %s Icons" % THEME_NAME if have else "Download %s Icons" % THEME_NAME)
        self.told.set_text("The %s icons by %s are in use." % (THEME_NAME, THEME_BY) if used else
                           "By %s, from GitHub. They are not part of Cheetah, and their page states no licence." % THEME_BY)

    def theme_pressed(self):
        if self.fetching: self.fetching.stop(); return
        used, have = self.theme_now()
        if used or have: conf.set("appearance", "icon_theme", "Cheetah" if used else have); self.show_theme(); return
        self.fetching = iconthemes.Fetch(THEME, self.told.set_text, self.fetched); self.get_theme.set_label("Stop")

    def fetched(self, ident, trouble):
        self.fetching = None
        if self.gone: return
        if ident: conf.set("appearance", "icon_theme", ident)
        self.show_theme()
        if trouble: alert(self, "The icons were not downloaded.", trouble, ("Cancel", "Try Again"), lambda b: b == "Try Again" and self.theme_pressed())


class WelcomeApp(App):
    ident, name, icon, blurb = "org.cheetah.Welcome", "Welcome", "cheetah", "Shows you around, and tells you what is new."

    def do_activate(self): (next((w for w in self.get_windows() if isinstance(w, Welcome)), None) or Welcome(self)).present()


def main(): run(WelcomeApp())


if __name__ == "__main__": main()
