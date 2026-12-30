"""International, Notifications, Printers, Bluetooth, Universal Access and Sharing."""
import os
import re
import socket
import subprocess

from .. import config
from ..ui import ask_text
from .kit import DRY, Gdk, Gio, GLib, Gtk, Pane, Pango, alert, button, conf, hbox, label, output, scrolled, spawn, system, themed_icon, vbox


# ---- International ----------------------------------------------------------------------

def locales():
    """[(name, description)] for the UTF-8 locales this computer has."""
    out, name = {}, None
    for line in output("locale", "-a", "-v").splitlines():
        m = re.match(r"\s*locale:\s*(\S+)", line)
        if m: name = m.group(1); continue
        m = re.match(r"\s*title\s*\|\s*(.+)", line)
        if m and name and re.search(r"\.utf-?8", name, re.I) and not name.startswith(("C.", "POSIX")):
            n = re.sub(r"\.utf-?8", ".UTF-8", name, flags=re.I)
            t = re.sub(r"\s*locale\s+for\s+", " — ", m.group(1).strip(), flags=re.I).strip()
            out.setdefault(n, t[0].upper() + t[1:] if t else n)
    return sorted(out.items(), key=lambda x: x[1].casefold())


SAMPLE = r"""import locale, time
locale.setlocale(locale.LC_ALL, "")
t = time.struct_time((2026, 1, 1, 15, 30, 0, 3, 1, -1))
try: money = locale.currency(1234.56, grouping=True)
except ValueError: money = "—"
print(time.strftime("%A, %x", t)); print(time.strftime("%X", t)); print(locale.format_string("%.2f", 1234567.89, grouping=True)); print(money)"""


class International(Pane):
    ident, title, icon = "international", "International", "pref-international"
    keywords = "language region locale formats date number currency translation"

    def build(self):
        rows = locales()
        self.form()
        self.row("Language:", self.pop("international", "language", [("", "As set for the whole computer")] + rows, fn=self.sample),
                 note="The language of menus and messages, in programs that have it.")
        self.row("Formats:", self.pop("international", "formats", [("", "The same as the language")] + rows, fn=self.sample),
                 note="How dates, times, numbers and money are written.")
        self.ex = [label("", "aqua-small") for _ in range(4)]
        g = Gtk.Grid(column_spacing=10, row_spacing=4, halign=Gtk.Align.CENTER)
        for n, t in enumerate(("Date:", "Time:", "Number:", "Money:")): g.attach(label(t, "aqua-small", x=1), 0, n, 1, 1); g.attach(self.ex[n], 1, n, 1, 1)
        f = Gtk.Frame(label=" Examples "); f.add(g); g.set_margin_top(6); g.set_margin_bottom(8); g.set_margin_start(12); g.set_margin_end(12)
        self.pack_start(f, False, False, 0)
        if len(rows) < 2:
            how = "by editing /etc/locale.gen and running “sudo locale-gen”" if shutil.which("emerge") else "with “sudo dpkg-reconfigure locales”"
            self.pack_start(label("Only a few languages are installed. An administrator can add more %s." % how, "aqua-small", wrap=True, max_width_chars=70), False, False, 0)
        self.pack_start(hbox(label("Takes effect the next time you log in.", "aqua-small"), None, button("Keyboard Layouts…", lambda: self.win.open_pane("keyboard")),
                             button("Log Out…", lambda: spawn("cheetah-ctl", "logout"))), False, False, 0)
        self.sample()

    def sample(self):
        fmt = conf.get("international", "formats") or conf.get("international", "language") or os.environ.get("LC_TIME") or os.environ.get("LANG", "C.UTF-8")
        env = {k: v for k, v in os.environ.items() if not k.startswith("LC_")}
        env["LC_ALL"] = fmt
        try: lines = subprocess.run(["python3", "-c", SAMPLE], env=env, capture_output=True, text=True, timeout=5).stdout.splitlines()
        except (OSError, subprocess.TimeoutExpired): lines = []
        for w, t in zip(self.ex, lines + ["—"] * 4): w.set_text(t)


# ---- Notifications ----------------------------------------------------------------------

class Notifications(Pane):
    ident, title, icon = "notifications", "Notifications", "pref-notifications"
    keywords = "alerts banners bubbles do not disturb quiet messages"

    def build(self):
        self.form()
        on = self.check("notifications", "enabled", "Show notifications from programs")
        quiet = self.check("notifications", "quiet", "Do Not Disturb: only list them under the bell, except urgent ones")
        quiet.set_margin_start(18)
        f = lambda *a: quiet.set_sensitive(on.get_active()); f(); on.connect("toggled", f)
        self.row(None, vbox(on, quiet, spacing=4))
        self.row(None, self.check("menubar", "notifications", "Show the bell in the menu bar"), note="It lists the notifications you missed, until you log out.")
        self.row("Show them at the:", self.pop("notifications", "position", [("top-right", "Top right"), ("top-left", "Top left"), ("bottom-right", "Bottom right"), ("bottom-left", "Bottom left")]))
        self.row("Keep them for:", self.slide("notifications", "seconds", 2, 20, 1, fmt=lambda v: "%d seconds" % v))
        self.row(None, self.check("notifications", "sound", "Play a sound when one arrives"))
        self.line()
        self.pack_start(label("Programs that have sent notifications. Untick one to silence it.", x=0), False, False, 0)
        self.store = Gtk.ListStore(bool, str)
        t = Gtk.TreeView(model=self.store, headers_visible=False)
        r = Gtk.CellRendererToggle(xpad=6); r.connect("toggled", self.toggled); t.append_column(Gtk.TreeViewColumn("", r, active=0))
        t.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END, ypad=2), text=1))
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(440, 130)
        self.pack_start(s, True, True, 0)
        self.pack_start(hbox(None, button("Send a Test Notification", self.test)), False, False, 0)
        self.fill(); self.syncs.append(self.fill)

    def senders(self):
        try:
            with open(os.path.join(os.path.dirname(config.path()), "notifiers")) as f: return sorted({l.strip() for l in f if l.strip()}, key=str.casefold)
        except OSError: return []

    def fill(self):
        muted = [m for m in conf.get("notifications", "muted").split(";") if m]
        self.store.clear()
        for n in self.senders(): self.store.append([n not in muted, n])

    def toggled(self, r, path):
        row = self.store[path]; row[0] = not row[0]
        conf.set("notifications", "muted", ";".join(x[1] for x in self.store if not x[0]))

    def test(self):
        try:
            Gio.bus_get_sync(Gio.BusType.SESSION, None).call_sync("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
                GLib.Variant("(susssasa{sv}i)", ("System Preferences", 0, "cheetah-preferences", "This is how notifications look", "They appear here, for as long as you chose.", [], {}, -1)), None, 0, 2000, None)
        except GLib.Error as e: alert(self.win, "No notification could be shown.", e.message)
        GLib.timeout_add(400, lambda: self.fill() and False)


# ---- Printers -----------------------------------------------------------------------------

def printers():
    """[(name, state text, enabled)], default name"""
    out, default = [], None
    for line in output("lpstat", "-p", "-d").splitlines():
        m = re.match(r"printer (\S+) (?:is )?(\w+)", line)
        if m: out.append((m.group(1), {"idle": "Ready", "printing": "Printing", "disabled": "Stopped"}.get(m.group(2), m.group(2).title()), m.group(2) != "disabled")); continue
        m = re.match(r"system default destination: (\S+)", line)
        if m: default = m.group(1)
    return out, default


class Printers(Pane):
    ident, title, icon = "printers", "Printers", "pref-printers"
    keywords = "print printer paper queue cups default scanner"

    def build(self):
        if not GLib.find_program_in_path("lpstat"):
            self.pack_start(label("Printing needs the cups-client package.", "aqua-strong"), False, False, 0); return
        self.store = Gtk.ListStore(str, str, str, str)            # name, status, default mark, icon
        t = self.tree = Gtk.TreeView(model=self.store)
        c = Gtk.TreeViewColumn("Printer"); p = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR, xpad=4, ypad=2); c.pack_start(p, False); c.add_attribute(p, "icon-name", 3)
        x = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(x, True); c.add_attribute(x, "text", 0); c.set_expand(True); t.append_column(c)
        t.append_column(Gtk.TreeViewColumn("Status", Gtk.CellRendererText(), text=1)); t.append_column(Gtk.TreeViewColumn("Default", Gtk.CellRendererText(xalign=.5), text=2))
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(470, 150); self.pack_start(s, True, True, 0)
        self.jobs = Gtk.ListStore(str, str, str)
        j = Gtk.TreeView(model=self.jobs)
        for n, h in enumerate(("Job", "Document owner", "Size")): j.append_column(Gtk.TreeViewColumn(h, Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END), text=n))
        self.jobtree = j
        sj = scrolled(j, Gtk.PolicyType.NEVER, frame=True); sj.set_size_request(470, 90)
        self.make_default = button("Make Default", self.set_default); self.cancel = button("Cancel Job", self.cancel_job)
        center = GLib.find_program_in_path("system-config-printer")
        self.pack_start(hbox(self.make_default, None, *([button("Add or Remove Printers…", lambda: spawn("system-config-printer"))] if center else [])), False, False, 0)
        self.pack_start(label("Waiting to print", "aqua-strong"), False, False, 0)
        self.pack_start(sj, False, False, 0)
        self.pack_start(hbox(None, button("Reload", self.fill), self.cancel), False, False, 0)
        if not center: self.pack_start(label("To add a printer, install Print Center (the system-config-printer package).", "aqua-small"), False, False, 0)
        t.get_selection().connect("changed", lambda *a: self.pick())
        j.get_selection().connect("changed", lambda *a: self.cancel.set_sensitive(bool(j.get_selection().get_selected()[1])))
        self.fill()
        self.timer = GLib.timeout_add_seconds(4, lambda: self.fill_jobs() or True)

    def closed(self):
        if getattr(self, "timer", 0): GLib.source_remove(self.timer)

    def fill(self):
        ps, default = printers()
        self.store.clear()
        for n, st, ok in ps: self.store.append([n, st, "✓" if n == default else "", "printer"])
        if not ps: self.store.append(["No printers are set up", "", "", "printer"])
        self.real = bool(ps)
        if ps: self.tree.get_selection().select_path(0)
        self.pick(); self.fill_jobs()

    def chosen(self):
        m, it = self.tree.get_selection().get_selected()
        return m[it][0] if it and self.real else None

    def pick(self):
        m, it = self.tree.get_selection().get_selected()
        self.make_default.set_sensitive(bool(it) and self.real and not m[it][2])

    def fill_jobs(self):
        self.jobs.clear()
        for line in output("lpstat", "-o").splitlines():
            p = line.split()
            if len(p) >= 3: self.jobs.append([p[0], p[1], "%s bytes" % p[2] if p[2].isdigit() else p[2]])
        self.cancel.set_sensitive(False)

    def set_default(self):
        n = self.chosen()
        if n: system(["lpoptions", "-d", n], lambda s, o, e: self.fill() if not s else alert(self.win, "The default printer could not be changed.", e))

    def cancel_job(self):
        m, it = self.jobtree.get_selection().get_selected()
        if it: system(["cancel", m[it][0]], lambda s, o, e: self.fill_jobs() if not s else alert(self.win, "The job could not be cancelled.", e))


# ---- Bluetooth ----------------------------------------------------------------------------

BLUEZ = "org.bluez"


class Bluetooth(Pane):
    ident, title, icon = "bluetooth", "Bluetooth", "pref-bluetooth"
    keywords = "wireless headphones keyboard mouse pair devices"

    def build(self):
        self.bus, self.adapter, self.found = None, None, {}
        try: self.bus = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
        except GLib.Error: pass
        self.state = label("", "aqua-strong")
        self.power = Gtk.Switch(valign=Gtk.Align.CENTER); self.power.connect("notify::active", self.flip)
        self.seen = Gtk.CheckButton(label="Let other devices find this computer"); self.seen.connect("toggled", self.discoverable)
        self.pack_start(hbox(themed_icon("pref-bluetooth", 32), self.state, None, label("Bluetooth:"), self.power, spacing=10), False, False, 0)
        self.pack_start(self.seen, False, False, 0)
        self.store = Gtk.ListStore(str, str, str, str)            # icon, name, status, object path
        t = self.tree = Gtk.TreeView(model=self.store)
        c = Gtk.TreeViewColumn("Device"); p = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.LARGE_TOOLBAR, xpad=4, ypad=2); c.pack_start(p, False); c.add_attribute(p, "icon-name", 0)
        x = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(x, True); c.add_attribute(x, "text", 1); c.set_expand(True); t.append_column(c)
        t.append_column(Gtk.TreeViewColumn("Status", Gtk.CellRendererText(), text=2))
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(460, 190); self.pack_start(s, True, True, 0)
        self.conn = button("Connect", self.connect_dev); self.forget = button("Forget", self.forget_dev); self.pair = button("Pair", self.pair_dev)
        setup = [button("Set Up New Device…", lambda: spawn("blueman-manager"))] if GLib.find_program_in_path("blueman-manager") else [button("Search for Devices", self.scan)]
        self.pack_start(hbox(*setup, None, self.forget, self.pair, self.conn), False, False, 0)
        t.get_selection().connect("changed", lambda *a: self.pick())
        if self.bus: self.sub = self.bus.signal_subscribe(BLUEZ, "org.freedesktop.DBus.Properties", "PropertiesChanged", None, None, 0, lambda *a: self.soon())
        self.soon_id = 0
        self.fill()

    def closed(self):
        if self.bus and getattr(self, "sub", None): self.bus.signal_unsubscribe(self.sub)
        if self.adapter and self.found: self.call(self.adapter, "org.bluez.Adapter1", "StopDiscovery")

    def soon(self):
        if not self.soon_id: self.soon_id = GLib.timeout_add(300, lambda: (setattr(self, "soon_id", 0), self.fill())[0] and False)

    def objects(self):
        try: return self.bus.call_sync(BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", None, None, 0, 3000, None).unpack()[0]
        except (GLib.Error, AttributeError): return {}

    def call(self, path, iface, method, args=None, done=None):
        def fin(bus, res):
            try: bus.call_finish(res)
            except GLib.Error as e:
                msg = e.message.split(":")[-1].strip()
                alert(self.win, "Bluetooth didn't do that.", msg + (". Pairing some devices needs Bluetooth Setup (the blueman package)." if method == "Pair" else ""))
            if done: done()
            self.soon()
        self.bus.call(BLUEZ, path, iface, method, args, None, 0, 60000 if method in ("Pair", "Connect") else 5000, None, fin)

    def set_prop(self, path, iface, name, value):
        if DRY: print("would set", path, name, value, flush=True); return
        self.call(path, "org.freedesktop.DBus.Properties", "Set", GLib.Variant("(ssv)", (iface, name, value)))

    def fill(self):
        objs = self.objects()
        ad = next(((p, i["org.bluez.Adapter1"]) for p, i in objs.items() if "org.bluez.Adapter1" in i), None)
        self.busy = True
        if not ad:
            self.adapter = None
            self.state.set_text("No Bluetooth hardware was found" if self.bus else "Bluetooth isn't available")
            for w in (self.power, self.seen, self.tree): w.set_sensitive(False)
        else:
            self.adapter, a = ad
            self.state.set_text(a.get("Alias") or a.get("Name") or "Bluetooth")
            self.power.set_sensitive(True); self.power.set_active(bool(a.get("Powered")))
            self.seen.set_sensitive(bool(a.get("Powered"))); self.seen.set_active(bool(a.get("Discoverable")))
            self.tree.set_sensitive(bool(a.get("Powered")))
        keep = self.chosen()
        self.store.clear()
        for p, i in sorted(objs.items(), key=lambda x: (not x[1].get("org.bluez.Device1", {}).get("Paired"), str(x[1].get("org.bluez.Device1", {}).get("Alias", "")).casefold())):
            d = i.get("org.bluez.Device1")
            if not d or not self.adapter or not p.startswith(self.adapter + "/"): continue
            if not d.get("Paired") and p not in self.found: continue
            st = "Connected" if d.get("Connected") else "Paired" if d.get("Paired") else "Not paired"
            it = self.store.append([d.get("Icon") or "bluetooth", d.get("Alias") or d.get("Name") or d.get("Address", "?"), st, p])
            if p == keep: self.tree.get_selection().select_iter(it)
        self.busy = False
        self.pick()

    def chosen(self):
        m, it = self.tree.get_selection().get_selected()
        return m[it][3] if it else None

    def pick(self):
        p = self.chosen(); row = next((r for r in self.store if r[3] == p), None)
        self.forget.set_sensitive(bool(row) and row[2] != "Not paired"); self.pair.set_sensitive(bool(row) and row[2] == "Not paired")
        self.conn.set_sensitive(bool(row) and row[2] != "Not paired"); self.conn.set_label("Disconnect" if row and row[2] == "Connected" else "Connect")

    def flip(self, sw, *a):
        if not self.busy and self.adapter: self.set_prop(self.adapter, "org.bluez.Adapter1", "Powered", GLib.Variant("b", sw.get_active()))

    def discoverable(self, b):
        if not self.busy and self.adapter: self.set_prop(self.adapter, "org.bluez.Adapter1", "Discoverable", GLib.Variant("b", b.get_active()))

    def scan(self):
        if not self.adapter: return
        if DRY: print("would search for devices", flush=True); return
        self.call(self.adapter, "org.bluez.Adapter1", "StartDiscovery")
        for p, i in self.objects().items():
            if "org.bluez.Device1" in i: self.found[p] = True
        GLib.timeout_add_seconds(3, lambda: ([self.found.setdefault(p, True) for p, i in self.objects().items() if "org.bluez.Device1" in i], self.fill(), False)[-1])

    def connect_dev(self):
        p = self.chosen(); row = next((r for r in self.store if r[3] == p), None)
        if not row: return
        if DRY: print("would", "disconnect" if row[2] == "Connected" else "connect", p, flush=True); return
        self.call(p, "org.bluez.Device1", "Disconnect" if row[2] == "Connected" else "Connect")

    def pair_dev(self):
        p = self.chosen()
        if p and not DRY: self.call(p, "org.bluez.Device1", "Pair", done=lambda: self.set_prop(p, "org.bluez.Device1", "Trusted", GLib.Variant("b", True)))

    def forget_dev(self):
        p = self.chosen()
        if not p: return
        name = next((r[1] for r in self.store if r[3] == p), "this device")

        def go(b):
            if b != "Forget": return
            if DRY: print("would forget", p, flush=True); return
            self.call(self.adapter, "org.bluez.Adapter1", "RemoveDevice", GLib.Variant("(o)", (p,)))
        alert(self.win, "Forget “%s”?" % name, "You will have to pair it again to use it.", ("Cancel", "Forget"), go)


# ---- Universal Access ---------------------------------------------------------------------

class UniversalAccess(Pane):
    ident, title, icon = "access", "Universal Access", "pref-access"
    keywords = "accessibility seeing hearing contrast larger pointer sticky slow bounce mouse keys motion zoom disability"

    def build(self):
        nb = Gtk.Notebook(); nb.set_size_request(500, -1)
        for title, fn in (("Seeing", self.seeing), ("Hearing", self.hearing), ("Keyboard", self.keyboard), ("Mouse", self.mouse)):
            box = vbox(spacing=10, margin=16); self.grid_parent = box; fn(box); nb.append_page(box, Gtk.Label(label=title))
        self.pack_start(nb, True, True, 0)

    def form_in(self, box): return self.form(box)

    def seeing(self, box):
        self.form_in(box)
        self.row("Text and controls:", self.pop("appearance", "dpi", [(96, "Normal"), (108, "A little larger"), (120, "Large (125%)"), (144, "Larger (150%)"), (192, "Double (200%)")]))
        self.row("Pointer:", self.pop("appearance", "cursor_size", [(24, "Normal"), (32, "Large"), (48, "Larger"), (64, "Largest")]))
        hc = os.path.isdir("/usr/share/themes/HighContrast")
        if hc:
            b = Gtk.CheckButton(label="Use high contrast")
            f = lambda: b.set_active(conf.get("appearance", "theme") == "HighContrast"); f(); self.syncs.append(f)
            b.connect("toggled", lambda b: self.put("appearance", "theme", "HighContrast" if b.get_active() else ""))
            self.row("Contrast:", b)
        self.row("Motion:", self.check("appearance", "animations", "Reduce motion: no zooming, sliding, genie or closing effects", invert=True))
        if not hc: box.pack_start(label("High contrast needs the gnome-themes-extra package.", "aqua-small"), False, False, 0)

    def hearing(self, box):
        self.form_in(box)
        self.row("Alerts:", self.check("sound", "event_sounds", "Play sounds for alerts and actions"))
        self.row(None, self.check("notifications", "sound", "Play a sound with notifications"))
        box.pack_start(hbox(None, button("Sound Preferences…", lambda: self.win.open_pane("sound")), button("Notifications…", lambda: self.win.open_pane("notifications"))), False, False, 0)

    def keyboard(self, box):
        self.form_in(box)
        st = self.check("access", "sticky_keys", "Sticky Keys: press Shift, Control, Alt or Super one at a time")
        beep = self.check("access", "sticky_beep", "Beep when a key is held"); beep.set_margin_start(18)
        f = lambda *a: beep.set_sensitive(st.get_active()); f(); st.connect("toggled", f)
        self.row(None, vbox(st, beep, label("Press a modifier twice to keep it down until you press it again.", "aqua-small", wrap=True, max_width_chars=56), spacing=4))
        sl = self.check("access", "slow_keys", "Slow Keys: a key must be held before it counts")
        d = self.slide("access", "slow_delay", 100, 1500, 50, "Short", "Long", width=200)
        bo = self.check("access", "bounce_keys", "Ignore quick repeated presses of the same key")
        d2 = self.slide("access", "bounce_delay", 100, 1500, 50, "Short", "Long", width=200)
        for chk, s in ((sl, d), (bo, d2)):
            g = lambda *a, c=chk, s=s: s.set_sensitive(c.get_active()); g(); chk.connect("toggled", g)
        self.row(None, vbox(sl, d, spacing=4)); self.row(None, vbox(bo, d2, spacing=4))
        box.pack_start(hbox(None, button("Keyboard Preferences…", lambda: self.win.open_pane("keyboard"))), False, False, 0)

    def mouse(self, box):
        self.form_in(box)
        mk = self.check("access", "mouse_keys", "Mouse Keys: move the pointer with the number pad")
        sp = self.slide("access", "mouse_speed", 2, 40, 1, "Slow", "Fast", width=220)
        f = lambda *a: sp.set_sensitive(mk.get_active()); f(); mk.connect("toggled", f)
        self.row(None, vbox(mk, label("8, 2, 4 and 6 move it; 5 clicks; 0 holds the button down.", "aqua-small"), spacing=4)); self.row("Top speed:", sp)
        self.row("Pointer size:", self.pop("appearance", "cursor_size", [(24, "Normal"), (32, "Large"), (48, "Larger"), (64, "Largest")]))
        box.pack_start(hbox(None, button("Mouse Preferences…", lambda: self.win.open_pane("mouse"))), False, False, 0)


# ---- Sharing --------------------------------------------------------------------------------

class Sharing(Pane):
    ident, title, icon = "sharing", "Sharing", "pref-sharing"
    keywords = "computer name hostname ssh remote login printer sharing network address"

    def build(self):
        self.name = label(socket.gethostname(), "aqua-strong", select=True)
        self.pack_start(hbox(label("Computer name:"), self.name, None, button("Change…", self.rename), spacing=8), False, False, 0)
        self.pack_start(label("Other computers on your network can reach this one at %s.local" % socket.gethostname(), "aqua-small"), False, False, 0)
        self.line()
        self.store = Gtk.ListStore(bool, str, str, str)          # on, service, what it does, key
        t = Gtk.TreeView(model=self.store, headers_visible=True)
        r = Gtk.CellRendererToggle(xpad=6); r.connect("toggled", self.toggled); t.append_column(Gtk.TreeViewColumn("On", r, active=0))
        t.append_column(Gtk.TreeViewColumn("Service", Gtk.CellRendererText(ypad=3), text=1))
        t.get_selection().connect("changed", self.explain)
        s = scrolled(t, Gtk.PolicyType.NEVER, frame=True); s.set_size_request(460, 90); self.pack_start(s, False, False, 0)
        self.about = label("", "aqua-small", wrap=True, max_width_chars=64); self.about.set_size_request(-1, 54); self.pack_start(self.about, False, False, 0)
        self.fill(); t.get_selection().select_path(0)

    def services(self):
        ssh = os.path.exists("/usr/sbin/sshd")
        # Debian calls the service "ssh", Gentoo "sshd"; without systemd it is OpenRC's to run
        ssh_name, systemd = "sshd" if shutil.which("emerge") else "ssh", os.path.isdir("/run/systemd/system")
        if not ssh: on_ssh = False
        elif systemd: on_ssh = output("systemctl", "is-active", ssh_name).strip() == "active"
        else: on_ssh = "started" in output("rc-service", ssh_name, "status")
        cups = GLib.find_program_in_path("cupsctl") or next((p for p in ("/usr/sbin/cupsctl", "/sbin/cupsctl") if os.path.exists(p)), None)
        shared = "_share_printers=1" in output(cups) if cups else False
        out = [("ssh", "Remote Login", on_ssh, ("Lets people with an account here log in from other computers with “ssh %s@%s.local”." % (os.environ.get("USER", "you"), socket.gethostname()))
                if ssh else "Install the openssh-server package to allow logging in from other computers.", ssh)]
        self.cups = cups
        if cups: out.append(("printers", "Printer Sharing", shared, "Lets other computers on your network use the printers connected to this one.", True))
        return out

    def fill(self):
        self.store.clear(); self.rows = {}
        for k, name, on, text, possible in self.services():
            self.store.append([on, name, text, k]); self.rows[k] = possible

    def explain(self, sel):
        m, it = sel.get_selected()
        if it: self.about.set_text(m[it][2])

    def toggled(self, r, path):
        row = self.store[path]; k, want = row[3], not row[0]
        if not self.rows.get(k): return
        name = "sshd" if shutil.which("emerge") else "ssh"
        if os.path.isdir("/run/systemd/system"): ssh = ["pkexec", "systemctl", "enable" if want else "disable", "--now", name]
        else: ssh = ["pkexec", "sh", "-c", ("rc-update add %s default; rc-service %s start" if want else "rc-update del %s default; rc-service %s stop") % (name, name)]
        cmd = {"ssh": ssh,                                                                                # polkit asks for an administrator
               "printers": ["pkexec", self.cups, "--share-printers" if want else "--no-share-printers"]}[k]
        system(cmd, lambda s, o, e: self.fill() if not s else alert(self.win, "That could not be changed.", e.strip() or "An administrator's password is needed."))
        if DRY: row[0] = want

    def rename(self):
        def go(t):
            t = re.sub(r"[^A-Za-z0-9-]+", "-", t).strip("-")
            if t and t != socket.gethostname(): system(["hostnamectl", "set-hostname", t], lambda s, o, e: alert(self.win, "The name could not be changed.", e) if s else self.name.set_text(t))
        ask_text(self.win, "Name of this computer on the network:", socket.gethostname(), "Change", go, detail="Letters, digits and hyphens.")
