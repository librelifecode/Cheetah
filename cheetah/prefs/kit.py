"""What every preference pane is built from: widgets that read and write settings."""
import os
import subprocess

from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, Pango, alert, button, hbox, label, run_async, scrolled, spawn, themed_icon, vbox

DRY = bool(os.environ.get("CHEETAH_DRY_RUN"))


def system(argv, done=None, stdin=None):
    """Run something that changes the computer itself. Test sessions only say what they would do."""
    if DRY: print("would run:", " ".join(argv), flush=True); done and done(0, "", ""); return
    run_async(argv, done or (lambda *a: None), stdin=stdin) if stdin is not None else run_async(argv, done or (lambda *a: None))


def output(*argv, timeout=5):
    try: return subprocess.run(argv, capture_output=True, text=True, timeout=timeout, errors="replace", env=dict(os.environ, LC_ALL="C.UTF-8")).stdout
    except (OSError, subprocess.TimeoutExpired): return ""


class Pane(Gtk.Box):
    ident = title = icon = ""
    margin = 22

    def __init__(self, win):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14, border_width=self.margin)
        self.win, self.syncs, self.busy, self.late = win, [], False, {}
        self.build()
        self.show_all()
        conf.watch(self.sync); self.connect("destroy", self._gone)

    def build(self): pass
    def closed(self): pass

    def _gone(self, *a):
        conf.unwatch(self.sync)
        for k in list(self.late): self._flush(k)
        self.closed()

    def sync(self):
        """The file changed, perhaps by another program."""
        self.busy = True
        for f in self.syncs: f()
        self.busy = False

    def put(self, group, key, value):
        if not self.busy: conf.set(group, key, value)

    def put_soon(self, group, key, value):
        """For sliders: write when the hand rests."""
        if self.busy: return
        k = group, key
        if k in self.late: GLib.source_remove(self.late[k][0])
        self.late[k] = GLib.timeout_add(120, lambda: self._flush(k, False)), value

    def _flush(self, k, cancel=True):
        src, v = self.late.pop(k)
        if cancel: GLib.source_remove(src)
        conf.set(*k, v)
        return False

    # --- layout
    def form(self, parent=None):
        g = Gtk.Grid(column_spacing=12, row_spacing=10, halign=Gtk.Align.CENTER); g.n = 0
        (parent or self).pack_start(g, False, False, 0)
        self.grid = g
        return g

    def row(self, text, *widgets, note=None):
        g = self.grid
        w = widgets[0] if len(widgets) == 1 else hbox(*widgets, spacing=8)
        if text is not None:
            l = label(text, x=1); l.set_valign(Gtk.Align.START if isinstance(w, Gtk.Box) and w.get_orientation() == Gtk.Orientation.VERTICAL else Gtk.Align.CENTER); g.attach(l, 0, g.n, 1, 1)
        w.set_halign(Gtk.Align.START) if not w.get_hexpand() else None
        g.attach(w, 1, g.n, 1, 1); g.n += 1
        if note: g.attach(label(note, "aqua-small", wrap=True, max_width_chars=60), 1, g.n, 1, 1); g.n += 1
        return w

    def line(self): self.pack_start(Gtk.Separator(), False, False, 2)

    # --- widgets bound to a setting
    def restore(self, group, key, text="Reset to Default"):
        """A button that forgets what the user chose; it is dim while there is nothing to forget."""
        def go():
            if (group, key) in self.late: GLib.source_remove(self.late.pop((group, key))[0])
            conf.unset(group, key); self.sync()
        b = button(text, go)
        f = lambda: b.set_sensitive(conf.get(group, key) != conf.default(group, key))
        f(); self.syncs.append(f)
        return b

    def check(self, group, key, text, invert=False):
        b = Gtk.CheckButton(label=text)
        f = lambda: b.set_active(conf.get(group, key) != invert)
        f(); self.syncs.append(f)
        b.connect("toggled", lambda b: self.put(group, key, b.get_active() != invert))
        return b

    def pop(self, group, key, rows, default=None, fn=None):
        c = Gtk.ComboBoxText()
        for v, t in rows: c.append(str(v), t)

        def f():
            v = str(conf.get(group, key, default)).lower() if isinstance(conf.get(group, key, default), bool) else str(conf.get(group, key, default))
            if not c.set_active_id(v): c.append(v, v); c.set_active_id(v)
        f(); self.syncs.append(f)
        c.connect("changed", lambda c: (self.put(group, key, c.get_active_id()), fn and fn()))
        return c

    def radios(self, group, key, rows, vertical=False):
        out, first = [], None
        for v, t in rows:
            b = Gtk.RadioButton.new_with_label_from_widget(first, t); first = first or b; b.v = v; out.append(b)

        def f(): [b.set_active(True) for b in out if b.v == conf.get(group, key)]
        f(); self.syncs.append(f)
        for b in out: b.connect("toggled", lambda b: b.get_active() and self.put(group, key, b.v))
        return (vbox if vertical else hbox)(*out, spacing=6 if vertical else 12)

    def slide(self, group, key, lo, hi, step, left="", right="", width=230, fmt=None, marks=()):
        s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, lo, hi, step); s.set_draw_value(False); s.set_size_request(width, -1)
        for m in marks: s.add_mark(m, Gtk.PositionType.BOTTOM, None)
        d = conf.get(group, key); whole = isinstance(d, int)
        val = label("", "aqua-small"); val.set_width_chars(12)

        def show(): val.set_text(fmt(s.get_value()) if fmt else "")

        def f(): s.set_value(conf.get(group, key)); show()
        f(); self.syncs.append(lambda: (group, key) in self.late or f())
        s.connect("value-changed", lambda s: (show(), self.put_soon(group, key, int(round(s.get_value())) if whole else round(s.get_value(), 3))))
        box = hbox(*([label(left, "aqua-small")] if left else []), s, *([label(right, "aqua-small")] if right else []), *([val] if fmt else []), spacing=6)
        box.scale = s
        return box
