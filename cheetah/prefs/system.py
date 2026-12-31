"""Windows, Shortcuts, Default Programs, Date & Time, My Account and Software Update."""
import datetime
import os
import pwd
import re
import shutil
import time

from .. import appdb
from ..ui import GdkPixbuf, app_button, ask_text, file_dialog, x11
from .kit import DRY, Gdk, Gio, GLib, Gtk, Pane, Pango, alert, button, conf, hbox, label, output, run_async, scrolled, spawn, system, themed_icon, vbox


def choose_app(parent, text, done, kind=None):
    """Pick a program from a list."""
    st = Gtk.ListStore(Gio.Icon, str, object); find = Gtk.SearchEntry(placeholder_text="Find")
    apps = [a for a in (Gio.AppInfo.get_recommended_for_type(kind) if kind else ())] or appdb.db().visible()
    for a in sorted(apps, key=lambda a: a.get_name().casefold()): st.append([a.get_icon() or Gio.ThemedIcon.new("application-x-executable"), a.get_name(), a])
    flt = st.filter_new(); flt.set_visible_func(lambda m, i, d: find.get_text().casefold() in m[i][1].casefold())
    t = Gtk.TreeView(model=flt, headers_visible=False, enable_search=False); c = Gtk.TreeViewColumn(""); p = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR, xpad=5, ypad=1); c.pack_start(p, False); c.add_attribute(p, "gicon", 0); r = Gtk.CellRendererText(); c.pack_start(r, True); c.add_attribute(r, "text", 1); t.append_column(c)
    s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(340, 240); find.connect("search-changed", lambda *a: flt.refilter())

    def go(b):
        m, it = t.get_selection().get_selected()
        if b == "Choose" and it: done(m[it][2])
    d = alert(parent, text, "", ("Cancel", "Choose"), go, icon="cheetah-preferences", extra=vbox(find, s, spacing=8)); t.connect("row-activated", lambda *a: d.response(2)); find.grab_focus()


def admin():
    """sudo for those who may use it; polkit asks for an administrator otherwise."""
    return "sudo" if shutil.which("sudo") and ("sudo" in output("id", "-Gn").split() or os.getuid() == 0) else "pkexec"


class Windows(Pane):
    ident, title, icon = "windows", "Windows", "pref-windows"

    def build(self):
        self.form()
        self.row("Double-clicking a title bar:", self.pop("windows", "double_click", [("minimize", "Minimizes the window"), ("zoom", "Zooms the window"), ("shade", "Rolls the window up"), ("none", "Does nothing")]))
        self.row("Bring windows forward:", self.pop("windows", "focus", [("click", "When I click them"), ("sloppy", "When the pointer is over them")]))
        self.row("Open new windows on:", self.pop("windows", "new_windows", [("pointer", "The screen with the pointer"), ("main", "The main screen")]), note="The main screen is the one chosen in Displays.")
        self.row("Move and resize with:", self.pop("windows", "mouse_modifier", [("Super", "Super and drag"), ("Alt", "Alt and drag"), ("None", "Title bar and edges only")]))
        self.row(None, vbox(self.check("windows", "snap", "Fill half the screen when dragged to an edge"), self.check("windows", "sheets", "Attach dialogs to their windows as sheets"), spacing=4))
        self.line(); self.form()
        s = Gtk.SpinButton.new_with_range(1, 9, 1); f = lambda: s.set_value(conf.get("windows", "workspaces")); f(); self.syncs.append(f); s.connect("value-changed", lambda s: self.put_soon("windows", "workspaces", int(s.get_value())))
        self.row("Workspaces:", s, note="Control-Alt-arrow keys move between them. The menu bar shows the current one.")
        self.line(); self.form()
        fx = self.check("windows", "compositing", "Use transparency, shadows and smooth effects"); sh = self.check("windows", "shadows", "Draw shadows under windows"); g = lambda *a: sh.set_sensitive(fx.get_active()); g(); fx.connect("toggled", g); sh.set_margin_start(18)
        self.row("Effects:", vbox(fx, sh, spacing=4), note="Turn the first one off on slow graphics or over remote connections. It applies the next time you log in.")


NAMES = {"switch-window": "Next window", "switch-window-back": "Previous window", "switch-same-app": "Next window of this program", "close": "Close window", "quit": "Quit program", "minimize": "Minimize", "hide": "Hide program", "zoom": "Zoom", "restore-size": "Back to normal size", "tile-left": "Left half of the screen", "tile-right": "Right half of the screen",
         "fullscreen": "Full screen", "shade": "Roll up or down", "above": "Keep in front", "move": "Move with the arrow keys", "resize": "Resize with the arrow keys", "expose": "Exposé: all windows", "expose-app": "Exposé: this program’s windows", "show-desktop": "Show the desktop", "workspace-next": "Next workspace", "workspace-prev": "Previous workspace", "carry-next": "Take window to the next workspace", "carry-prev": "Take window to the previous workspace",
         "launchpad": "Show Launchpad", "launcher": "Open, find or work out anything", "clipboard": "Clipboard history", "dictionary": "Look up the selected text", "characters": "Characters and emoji", "terminal": "New Terminal window", "finder": "New Finder window", "force-quit": "Force Quit…", "logout": "Log out, restart or shut down", "power-button": "Power button", "sleep": "Sleep", "lock": "Lock the screen", "grab-screen": "Picture of the screen", "grab-selection": "Picture of a part", "grab-window": "Picture of the front window", "record": "Record the screen, or stop",
         "volume-up": "Louder", "volume-down": "Quieter", "volume-mute": "Mute", "mic-mute": "Mute the microphone", "media-play": "Play or pause", "media-stop": "Stop", "media-next": "Next track", "media-prev": "Previous track", "brightness-up": "Brighter", "brightness-down": "Dimmer"}
KEYS = {"Super": "Super", "Ctrl": "Control", "Alt": "Alt", "Shift": "Shift", "space": "Space", "period": ".", "grave": "`", "Escape": "Esc", "Up": "↑", "Down": "↓", "Left": "←", "Right": "→", "XF86AudioRaiseVolume": "🔊 key", "XF86AudioLowerVolume": "🔉 key", "XF86AudioMute": "🔇 key", "Print": "Print Screen"}


def pretty(combo): return "   or   ".join("-".join(KEYS.get(k, k.replace("XF86", "").upper() if len(k) == 1 else k.replace("XF86", "")) for k in c.split("+")) for c in combo.split(";") if c)


class Shortcuts(Pane):
    ident, title, icon = "shortcuts", "Shortcuts", "pref-shortcuts"

    def build(self):
        self.defaults = dict(l.split("=", 1) for l in output("cheetah-wm", "--shortcuts").splitlines() if "=" in l)
        for i in range(1, conf.get("windows", "workspaces") + 1): self.defaults["workspace-%d" % i] = "Ctrl+Alt+%d" % i
        self.pack_start(label("Double-click a shortcut, then press the new keys. Backspace turns it off.", x=0), False, False, 0)
        self.store = Gtk.ListStore(str, str, str, bool)                     # action or key, name, keys, is a command
        t = self.tree = Gtk.TreeView(model=self.store, enable_search=False)
        for n, c, w in (("Action", 1, 260), ("Keys", 2, 250)): r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); col = Gtk.TreeViewColumn(n, r, text=c); col.set_sizing(Gtk.TreeViewColumnSizing.FIXED); col.set_fixed_width(w); t.append_column(col)
        t.connect("row-activated", lambda *a: self.record()); t.get_selection().connect("changed", lambda *a: self.pick())
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(540, 300); self.pack_start(s, True, True, 0)
        self.rm = button("Remove Command", self.remove)
        self.pack_start(hbox(button("Add Command…", self.add_command), self.rm, None, button("Use Defaults", self.reset), button("Change…", self.record)), False, False, 0)
        self.fill(); self.syncs.append(self.fill); self.pick()
        self.shots = label("", ellipsize=Pango.EllipsizeMode.MIDDLE, max_width_chars=34)
        self.pack_start(hbox(label("Save pictures of the screen in:"), self.shots, None, button("Choose…", self.ask_shots), self.restore("grab", "folder")), False, False, 0)
        self.syncs.append(self.show_shots); self.show_shots()

    def show_shots(self):
        from ..apps.grab import folder_for
        p = folder_for(); home = GLib.get_home_dir()
        self.shots.set_text("~" + p[len(home):] if p.startswith(home + "/") else p); self.shots.set_tooltip_text(p)

    def ask_shots(self): file_dialog(self.win, folders=True, title="Choose a Folder for Pictures of the Screen", done=lambda p: (conf.set("grab", "folder", p), self.sync()))

    def value(self, a): return conf.get("shortcuts", a, None) if conf.get("shortcuts", a, None) is not None else self.defaults.get(a, "")

    def fill(self):
        sel = self.chosen(); self.store.clear()
        for a in self.defaults: self.store.append([a, NAMES.get(a) or a.replace("workspace-", "Workspace "), pretty(self.value(a)), False])
        for k in conf.keys("commands"): self.store.append([k, "Run: " + conf.get("commands", k, ""), pretty(k), True])
        for r in self.store:
            if sel and r[0] == sel[0]: self.tree.get_selection().select_path(r.path)

    def chosen(self): m, it = self.tree.get_selection().get_selected(); return tuple(m[it]) if it else None
    def pick(self): c = self.chosen(); self.rm.set_sensitive(bool(c and c[3]))

    def record(self):
        c = self.chosen()
        if c: self.ask(c[1], lambda k: self.put_keys(c, k))

    def ask(self, name, done):
        """Hold the keyboard so that even the window manager's own keys can be recorded."""
        show = label("…", "aqua-strong", x=.5); d = alert(self.win, "Press the new keys for “%s”." % name, "Escape keeps the old ones. Backspace turns the shortcut off.", ("Cancel",), lambda b: seat.ungrab(), icon="pref-shortcuts", extra=show)
        seat = Gdk.Display.get_default().get_default_seat()

        def key(w, e):
            ok, sym, *_ = Gdk.Keymap.get_for_display(w.get_display()).translate_keyboard_state(e.hardware_keycode, Gdk.ModifierType(0), e.group)
            n = Gdk.keyval_name(sym) or ""; M = Gdk.ModifierType
            mods = [m for b, m in ((M.MOD4_MASK, "Super"), (M.CONTROL_MASK, "Ctrl"), (M.MOD1_MASK, "Alt"), (M.SHIFT_MASK, "Shift")) if e.state & b]
            if re.match(r"(Super|Control|Alt|Shift|Meta|Hyper)_[LR]$|Caps_Lock|Num_Lock|ISO_", n): show.set_text("-".join(KEYS.get(m, m) for m in mods) + "…"); return True
            if n == "Escape" and not mods: d.response(1); return True
            if n == "BackSpace" and not mods: d.response(1); done(""); return True
            if not mods and not re.match(r"F\d+$|XF86|Print|Pause|Menu|Scroll", n): show.set_text("Add Super, Control or Alt"); return True
            d.response(1); done("+".join(mods + [n])); return True
        d.connect("key-press-event", key)
        d.connect("map-event", lambda *a: GLib.timeout_add(120, lambda: seat.grab(d.get_window(), Gdk.SeatCapabilities.KEYBOARD, True, None, None, None, None) and False) and False)

    def put_keys(self, c, k):
        clash = next((r for r in self.store if k and r[0] != c[0] and k in (r[0] if r[3] else self.value(r[0])).split(";")), None)

        def go(b="Use Here"):
            if b != "Use Here": return
            if clash:
                if clash[3]: conf.unset("commands", clash[0])
                else: conf.set("shortcuts", clash[0], ";".join(x for x in self.value(clash[0]).split(";") if x != k))
            if c[3]:
                cmd = conf.get("commands", c[0], ""); conf.unset("commands", c[0]); k and conf.set("commands", k, cmd)
            else: conf.set("shortcuts", c[0], k)
            self.fill()
        if clash: alert(self.win, "“%s” already uses these keys." % clash[1], "", ("Cancel", "Use Here"), go)
        else: go()

    def add_command(self):
        def got(t):
            t = t.strip()
            if t: GLib.timeout_add(250, lambda: self.ask(t, lambda k: k and self.put_keys((k, t, k, True), k) or k and (conf.set("commands", k, t), self.fill())) and False)
        ask_text(self.win, "Command to run:", "", "Next", got, detail="For example: firefox, or cheetah-terminal -e htop")

    def remove(self): c = self.chosen(); c and c[3] and (conf.unset("commands", c[0]), self.fill())

    def reset(self):
        def go(b):
            if b == "Use Defaults": [conf.unset("shortcuts", k) for k in list(conf.keys("shortcuts"))]; self.fill()
        alert(self.win, "Do you want to go back to the original shortcuts?", "Your own commands stay.", ("Cancel", "Use Defaults"), go)


def cheetah_programs():
    """[(program, kinds of files)] for Cheetah's own programs, with only the kinds another program opens at present."""
    out = []
    for a in Gio.AppInfo.get_all():
        if not (a.get_id() or "").startswith("org.cheetah."): continue
        now = lambda t: (lambda d: d and d.get_id())(Gio.AppInfo.get_default_for_type(t, False))
        types = [t for t in a.get_supported_types() if now(t) != a.get_id()]
        if types: out.append((a, types))
    return sorted(out, key=lambda r: r[0].get_name().casefold())


class Defaults(Pane):
    ident, title, icon = "defaults", "Default Programs", "pref-defaults"
    KINDS = (("Web browser", ("x-scheme-handler/http", "x-scheme-handler/https", "text/html", "x-scheme-handler/about", "application/xhtml+xml")), ("Mail", ("x-scheme-handler/mailto", "message/rfc822")), ("Text", ("text/plain", "text/markdown", "text/x-log", "text/csv", "application/json", "text/x-python", "text/x-csrc", "text/x-shellscript")),
             ("Pictures", ("image/png", "image/jpeg", "image/gif", "image/webp", "image/tiff", "image/bmp", "image/svg+xml")), ("PDF documents", ("application/pdf",)), ("Music", ("audio/mpeg", "audio/ogg", "audio/flac", "audio/x-wav", "audio/mp4", "audio/x-vorbis+ogg", "audio/x-opus+ogg")), ("Movies", ("video/mp4", "video/x-matroska", "video/webm", "video/x-msvideo", "video/quicktime", "video/mpeg", "video/ogg")),
             ("Archives", ("application/zip", "application/x-tar", "application/x-compressed-tar", "application/x-7z-compressed", "application/vnd.rar", "application/x-xz-compressed-tar", "application/gzip")), ("Folders", ("inode/directory",)), ("Calendar", ("text/calendar",)))

    def build(self):
        self.pack_start(label("Double-clicked files and links open with these programs."), False, False, 0)
        self.form()
        for name, types in self.KINDS:
            b = app_button(types[0]); b.set_size_request(260, -1)
            b.append_separator(); b.append_custom_item("other", "Other…", Gio.ThemedIcon.new("folder-open")); b.set_active(0); b.now = Gio.AppInfo.get_default_for_type(types[0], False)
            b.connect("changed", self.chosen, types); b.connect("custom-item-activated", lambda b, n, t=types: choose_app(self.win, "Choose a program:", lambda a: self.use(a, t)))
            self.row(name + ":", b)
        self.ours = button("Use Cheetah’s Programs…", self.take_over); self.ours.set_sensitive(bool(cheetah_programs()))
        self.pack_start(hbox(None, self.ours, None), False, False, 0)
        self.pack_start(label("Makes Finder, TextEdit, Preview, Player, Expander and the others open everything they can. Your web browser and mail program stay.", "aqua-small", x=.5, wrap=True, max_width_chars=70, justify=Gtk.Justification.CENTER), False, False, 0)

    def take_over(self):
        rows = cheetah_programs()

        def go(b):
            if b != "Use Cheetah’s": return
            try: [a.set_as_default_for_type(t) for a, types in rows for t in types]
            except GLib.Error as e: alert(self.win, "That could not be saved.", e.message)
            GLib.timeout_add(150, lambda: self.win.open_pane("defaults", True) and False)
        alert(self.win, "Do you want to open your files with Cheetah’s programs?", "This changes what opens in %s. It counts for your other desktops too. You can choose others here again at any time." % ", ".join(a.get_name() for a, _ in rows), ("Cancel", "Use Cheetah’s"), go, icon="pref-defaults")

    def chosen(self, b, types):
        a = b.get_app_info()
        if a and (not b.now or a.get_id() != b.now.get_id()): b.now = a; self.use(a, types, False)

    def use(self, a, types, again=True):
        for t in types:
            try:
                if t == types[0] or not a.get_supported_types() or t in a.get_supported_types(): a.set_as_default_for_type(t)
            except GLib.Error as e: alert(self.win, "That could not be saved.", e.message); return
        if again: GLib.timeout_add(150, lambda: self.win.open_pane("defaults", True) and False)


class DateTime(Pane):
    ident, title, icon = "datetime", "Date & Time", "pref-datetime"

    def build(self):
        self.face = Gtk.DrawingArea(); self.face.set_size_request(150, 150); self.face.connect("draw", self.draw)
        self.auto = Gtk.CheckButton(label="Set the date and time automatically"); self.own = False
        self.cal = Gtk.Calendar(); now = datetime.datetime.now(); self.cal.select_month(now.month - 1, now.year); self.cal.select_day(now.day)
        self.h, self.m, self.s = (Gtk.SpinButton.new_with_range(0, n, 1) for n in (23, 59, 59))
        for w in (self.h, self.m, self.s): w.set_width_chars(2); w.set_wrap(True); w.connect("output", lambda w: w.set_text("%02d" % w.get_value()) or True)
        self.now = label("", "aqua-strong", x=.5); self.fresh = True
        self.sets = hbox(self.h, label(":"), self.m, label(":"), self.s, button("Set", self.set_time), spacing=4)
        self.pack_start(hbox(None, vbox(self.face, self.now, spacing=8), vbox(self.auto, self.cal, self.sets, spacing=8), None, spacing=26), False, False, 0)
        self.line(); self.form()
        self.areas, self.city = Gtk.ComboBoxText(), Gtk.ComboBoxText(wrap_width=0)
        self.zones = {}
        for z in output("timedatectl", "list-timezones").split() or sorted(__import__("zoneinfo").available_timezones()):
            a, _, c = z.partition("/")
            if c: self.zones.setdefault(a, []).append(c)
        self.zones["Etc"] = sorted(set(self.zones.get("Etc", []) + ["UTC"]))
        for a in sorted(self.zones): self.areas.append(a, a.replace("Etc", "Universal"))
        self.areas.connect("changed", self.cities); self.city.connect("changed", lambda c: self.set_zone())
        self.row("Time zone:", self.areas, self.city); self.row("Menu bar:", vbox(self.check("menubar", "clock", "Show the date and time"), self.check("menubar", "clock_24h", "Use a 24-hour clock"), self.check("menubar", "clock_seconds", "Show seconds"), spacing=4))
        self.pack_start(hbox(None, button("Open the Clock", lambda: spawn("cheetah-clock")), None), False, False, 0)
        self.auto.connect("toggled", self.ntp); self.read(); self.tick(); self.timer = GLib.timeout_add(1000, self.tick)

    def closed(self): GLib.source_remove(self.timer)

    def read(self):
        f = dict(l.split("=", 1) for l in output("timedatectl", "show").splitlines() if "=" in l)
        z = f.get("Timezone") or os.path.realpath("/etc/localtime").partition("zoneinfo/")[2] or "Etc/UTC"; a, _, c = z.partition("/")
        self.own = True; self.auto.set_active(f.get("NTP") == "yes"); self.auto.set_sensitive(f.get("CanNTP", "no") == "yes")
        if not self.areas.set_active_id(a if c else "Etc"): self.areas.set_active(0)
        self.city.set_active_id(c or a); self.own = False
        for w in (self.cal, self.sets): w.set_sensitive(not self.auto.get_active())

    def cities(self, c):
        was, self.own = self.own, True; self.city.remove_all()
        for x in self.zones.get(c.get_active_id(), ()): self.city.append(x, x.replace("_", " ").replace("/", ", "))
        self.own = was

    def tick(self):
        t = time.localtime(); self.now.set_text(time.strftime("%H:%M:%S" if conf.get("menubar", "clock_24h") else "%-I:%M:%S %p", t)); self.face.queue_draw()
        if self.auto.get_active() or self.fresh: self.h.set_value(t.tm_hour); self.m.set_value(t.tm_min); self.s.set_value(t.tm_sec); self.fresh = False
        return True

    def draw(self, w, cr):
        import math
        cr.translate(75, 75); t = time.localtime(); r = 68
        cr.arc(0, 0, r, 0, 7); cr.set_source_rgb(1, 1, 1); cr.fill_preserve(); cr.set_source_rgb(.5, .5, .55); cr.set_line_width(3); cr.stroke()
        for k in range(60): cr.save(); cr.rotate(k * math.pi / 30); cr.set_line_width(2 if k % 5 == 0 else 1); cr.set_source_rgb(.25, .25, .3); cr.move_to(0, -r + 4); cr.line_to(0, -r + (12 if k % 5 == 0 else 7)); cr.stroke(); cr.restore()
        cr.set_line_cap(1)
        for turn, l, wd, c in (((t.tm_hour % 12 + t.tm_min / 60) / 12, .52, 5, (.1, .1, .15)), ((t.tm_min + t.tm_sec / 60) / 60, .78, 3.4, (.1, .1, .15)), (t.tm_sec / 60, .82, 1.3, (.85, .1, .1))): cr.save(); cr.rotate(turn * 2 * math.pi); cr.set_line_width(wd); cr.set_source_rgb(*c); cr.move_to(0, 8); cr.line_to(0, -r * l); cr.stroke(); cr.restore()

    def said(self, st, out, err):
        if st: alert(self.win, "The clock could not be changed.", (err or out).strip()[:300])
        GLib.timeout_add(400, lambda: self.get_parent() and self.read() and False)

    def ntp(self, b):
        for w in (self.cal, self.sets): w.set_sensitive(not b.get_active())
        if not self.own: system(["timedatectl", "set-ntp", "true" if b.get_active() else "false"], self.said)

    def set_time(self): y, m, d = self.cal.get_date(); system(["timedatectl", "set-time", "%04d-%02d-%02d %02d:%02d:%02d" % (y, m + 1, d, self.h.get_value(), self.m.get_value(), self.s.get_value())], self.said)

    def set_zone(self):
        if self.own or not self.city.get_active_id(): return
        a, c = self.areas.get_active_id(), self.city.get_active_id(); system(["timedatectl", "set-timezone", "UTC" if (a, c) == ("Etc", "UTC") else a + "/" + c], self.said)


class Accounts(Pane):
    ident, title, icon = "accounts", "My Account", "pref-accounts"
    FACE = os.path.expanduser("~/.face")

    def build(self):
        u = pwd.getpwuid(os.getuid()); full = u.pw_gecos.split(",")[0]
        self.pic = Gtk.Image(); self.show_face()
        b = Gtk.Button(tooltip_text="Change the picture", relief=Gtk.ReliefStyle.NONE); b.add(self.pic); b.connect("clicked", lambda *a: self.change_face())
        from ..docapp import takes_files
        takes_files(b, lambda p: self.set_face(p[0]))
        boss = admin() == "sudo"
        self.pack_start(hbox(b, vbox(label(full or u.pw_name, "aqua-strong"), label("Short name: " + u.pw_name, "aqua-small"), label("This account can manage the computer" if boss else "Standard account", "aqua-small"), hbox(button("Picture…", self.change_face), button("Change Password…", self.password)), spacing=6), spacing=18), False, False, 0)
        self.line()
        self.pack_start(label("Everyone on this computer:"), False, False, 0)
        st = Gtk.ListStore(str, str, str); t = Gtk.TreeView(model=st)
        for n, c in (("Name", 0), ("Short name", 1), ("Kind", 2)): col = Gtk.TreeViewColumn(n, Gtk.CellRendererText(xpad=4), text=c); col.set_expand(c == 0); t.append_column(col)
        try: sudo = __import__("grp").getgrnam("sudo").gr_mem
        except KeyError: sudo = []
        for p in pwd.getpwall():
            if 1000 <= p.pw_uid < 60000: st.append([p.pw_gecos.split(",")[0] or p.pw_name, p.pw_name, "Administrator" if p.pw_name in sudo else "Standard"])
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(480, 120); self.pack_start(s, True, True, 0)
        self.pack_start(hbox(button("New Account…", self.new), None), False, False, 0)

    def show_face(self):
        try: pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(self.FACE, 72, 72, True)
        except GLib.Error: pb = None
        if pb: self.pic.set_from_pixbuf(pb)
        else: self.pic.set_from_icon_name("avatar-default", Gtk.IconSize.INVALID); self.pic.set_pixel_size(72)

    def change_face(self): file_dialog(self.win, filters=[("Pictures", ("*.png", "*.jpg", "*.jpeg", "*.webp", "*.svg"))], done=self.set_face)

    def set_face(self, p):
        try:
            pb = GdkPixbuf.Pixbuf.new_from_file(p); n = min(pb.get_width(), pb.get_height()); sq = pb.new_subpixbuf((pb.get_width() - n) // 2, (pb.get_height() - n) // 3, n, n)
            sq.scale_simple(192, 192, GdkPixbuf.InterpType.BILINEAR).savev(self.FACE, "png", [], [])
        except GLib.Error as e: alert(self.win, "The picture could not be used.", e.message); return
        self.show_face()

    def password(self): spawn("cheetah-terminal", "--new-window", "-e", "echo 'Type your current password, then the new one twice.'; passwd; echo; read -p 'Press Return to close.' x")

    def new(self):
        def got(t):
            n = re.sub(r"[^a-z0-9_-]", "", t.strip().lower())[:32].lstrip("-0123456789")
            if n: spawn("cheetah-terminal", "--new-window", "-e", "%s adduser %s; echo; read -p 'Press Return to close.' x" % (admin(), n))
        ask_text(self.win, "Short name of the new account:", "", "Continue", got, detail="Small letters and digits. A Terminal window asks for the rest.")


class Software(Pane):
    ident, title, icon = "software", "Software Update", "pref-software"

    def build(self):
        self.head = label("Checking…", "aqua-strong"); self.when = label("", "aqua-small")
        self.pack_start(hbox(themed_icon("pref-software", 48), vbox(self.head, self.when, spacing=4), spacing=14), False, False, 0)
        self.store = Gtk.ListStore(str, str); t = Gtk.TreeView(model=self.store)
        for n, c in (("Package", 0), ("New version", 1)): col = Gtk.TreeViewColumn(n, Gtk.CellRendererText(xpad=4, ellipsize=Pango.EllipsizeMode.END), text=c); col.set_expand(True); t.append_column(col)
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(480, 220); self.pack_start(s, True, True, 0)
        more = next((c for c in ("gnome-software", "plasma-discover", "synaptic-pkexec") if shutil.which(c)), None)
        self.pack_start(hbox(*([button("Get More Programs…", lambda: spawn(more))] if more else []), None, button("Check Now", self.check_now), button("Install…", self.install, default=True)), False, False, 0)
        self.pack_start(label("Both buttons open a Terminal window, where an administrator's password is needed.", "aqua-small"), False, False, 0)
        self.look()

    def look(self):
        if shutil.which("emerge"): self.head.set_text("Check Now looks for updates in a Terminal window."); return
        if not shutil.which("apt"): self.head.set_text("This computer does not use Debian packages."); return

        def got(st, out, err):
            if not self.get_parent(): return
            self.store.clear()
            for l in out.splitlines():
                m = re.match(r"([^/\s]+)/\S+ (\S+) ", l)
                if m: self.store.append(m.groups())
            n = len(self.store); self.head.set_text("Your software is up to date." if not n else "%d update%s can be installed." % (n, "" if n == 1 else "s"))
        run_async(["apt", "list", "--upgradable"], got)
        times = [os.path.getmtime(p) for p in ("/var/lib/apt/periodic/update-success-stamp", "/var/lib/apt/lists/partial", "/var/lib/apt/lists") if os.path.exists(p)]
        if times: self.when.set_text("Last checked: " + time.strftime("%A, %e %B, %H:%M", time.localtime(max(times))))

    def check_now(self):
        if shutil.which("emerge"): self.term("%s emaint sync -a && emerge --pretend --update --deep --newuse @world" % admin())
        else: self.term(admin() + " apt update")
    def install(self):
        if shutil.which("emerge"): self.term("%s emaint sync -a && %s emerge --ask --update --deep --newuse @world" % (admin(), admin()))
        else: self.term("%s apt update && %s apt upgrade" % (admin(), admin()))
    def term(self, c): spawn("cheetah-terminal", "--new-window", "-e", c + "; echo; read -p 'Press Return to close.' x")
