"""Stickies: notes that stay on the desktop. They are saved as you type."""
import json
import os

from .. import spelling
from ..ui import EDIT_PLAIN, HELP, App, Gdk, Gio, GLib, Gtk, Pango, alert, file_dialog, popup, run, spawn

COLORS = {"Yellow": ("#fef49c", "#fdea3d"), "Blue": ("#adf4ff", "#7ee3f6"), "Green": ("#b2ff9b", "#8af06c"), "Pink": ("#ffc7e9", "#ff9fd9"), "Purple": ("#d6c9ff", "#b9a6fb"), "Gray": ("#eeeeee", "#d2d2d2")}
FILE = os.path.join(GLib.get_user_data_dir(), "cheetah", "stickies.json")
WELCOME = "Stickies\n\nWrite something here. Notes are saved while you type.\n\n• Drag the bar at the top to move a note.\n• Double-click it to roll the note up.\n• The Color menu changes the paper."


class Note(Gtk.ApplicationWindow):
    def __init__(self, app, d):
        super().__init__(application=app, title="Note", decorated=False)
        self.app, self.d = app, d
        self.set_default_size(d.get("w", 240), d.get("h", 200))
        if "x" in d: self.move(d["x"], d["y"])
        self.buf = Gtk.TextBuffer(text=d.get("text", ""))
        self.view = Gtk.TextView(buffer=self.buf, wrap_mode=Gtk.WrapMode.WORD_CHAR, left_margin=6, right_margin=6, top_margin=4, bottom_margin=6)
        self.view.connect("button-press-event", lambda *a: False)
        self.bar = Gtk.DrawingArea(); self.bar.set_size_request(-1, 13)
        self.bar.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK)
        self.bar.connect("draw", self.draw_bar); self.bar.connect("button-press-event", self.press)
        self.sw = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER); self.sw.add(self.view)
        self.sw.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.EXTERNAL)
        self.grip = Gtk.EventBox(halign=Gtk.Align.END, valign=Gtk.Align.END); self.grip.set_size_request(12, 12); self.grip.set_visible_window(False)
        self.grip.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.grip.connect("button-press-event", lambda w, e: self.begin_resize_drag(Gdk.WindowEdge.SOUTH_EAST, 1, int(e.x_root), int(e.y_root), e.time))
        self.grip.connect_after("draw", self.draw_grip)
        o = Gtk.Overlay(); o.add(self.sw); o.add_overlay(self.grip)
        v = Gtk.Box(orientation=Gtk.Orientation.VERTICAL); v.pack_start(self.bar, False, False, 0); v.pack_start(o, True, True, 0)
        self.add(v)
        self.provider = Gtk.CssProvider()
        for w in (self, self.view): w.get_style_context().add_provider(self.provider, Gtk.STYLE_PROVIDER_PRIORITY_USER)
        for n, fn in (("close", self.shut), ("cut", lambda: self.view.emit("cut-clipboard")), ("copy", lambda: self.view.emit("copy-clipboard")), ("paste", lambda: self.view.emit("paste-clipboard")), ("select-all", lambda: self.view.emit("select-all", True)),
                      ("bigger", lambda: self.size(1)), ("smaller", lambda: self.size(-1)), ("roll", self.roll), ("export", self.export)):
            a = Gio.SimpleAction.new(n, None); a.connect("activate", lambda a, p, fn=fn: fn()); self.add_action(a)
        a = Gio.SimpleAction.new_stateful("color", GLib.VariantType("s"), GLib.Variant("s", d.get("color", "Yellow"))); a.connect("activate", self.recolor); self.add_action(a)
        a = Gio.SimpleAction.new_stateful("front", None, GLib.Variant("b", d.get("front", False))); a.connect("activate", self.front); self.add_action(a)
        spelling.install(self, self.view, "stickies")
        self.set_keep_above(d.get("front", False))
        self.dress()
        self.buf.connect("changed", lambda *a: app.save_soon()); self.connect("configure-event", lambda *a: app.save_soon() and False); self.connect("delete-event", lambda *a: self.shut() or True)
        self.connect("notify::is-active", lambda *a: self.bar.queue_draw())
        self.show_all()
        if d.get("rolled"): self.sw.get_parent().hide(); self.resize(d.get("w", 240), 13)
        self.view.grab_focus()

    def dress(self):
        paper, bar = COLORS.get(self.d.get("color"), COLORS["Yellow"])
        self.provider.load_from_data(("window, textview, textview text { background: %s; background-color: %s; color: #1c1c14; } textview { font-size: %dpt; }" % (paper, paper, self.d.get("size", 11))).encode())
        self.bar.queue_draw()

    def draw_bar(self, w, cr):
        c = Gdk.RGBA(); c.parse(COLORS.get(self.d.get("color"), COLORS["Yellow"])[1]); Gdk.cairo_set_source_rgba(cr, c); cr.paint()
        if self.is_active(): cr.set_source_rgba(0, 0, 0, .45); cr.set_line_width(1); cr.rectangle(3.5, 3.5, 6, 6); cr.stroke()
        if self.d.get("rolled"):
            cr.set_source_rgba(0, 0, 0, .75); cr.set_font_size(9); cr.move_to(16, 10); cr.show_text(self.text().strip().split("\n")[0][:40])
        cr.set_source_rgba(0, 0, 0, .18); cr.rectangle(0, 12, w.get_allocated_width(), 1); cr.fill()

    def draw_grip(self, w, cr):
        cr.set_source_rgba(0, 0, 0, .25); cr.set_line_width(1)
        for k in (3, 6, 9): cr.move_to(11.5, k + .5); cr.line_to(k + .5, 11.5); cr.stroke()

    def press(self, w, e):
        if e.button == 3:
            popup(self, [(c, "win.color::" + c) for c in COLORS] + [None, ("Keep in Front", "win.front"), ("Roll Up", "win.roll"), None, ("New Note", "app.new"), ("Delete Note…", "win.close")], e); return True
        if e.button != 1: return False
        if e.type == Gdk.EventType._2BUTTON_PRESS: self.roll()
        elif e.x < 13 and self.is_active(): self.shut()
        elif e.type == Gdk.EventType.BUTTON_PRESS: self.begin_move_drag(1, int(e.x_root), int(e.y_root), e.time)
        return True

    def roll(self):
        body = self.sw.get_parent()
        if not self.d.get("rolled"): self.d["w"], self.d["h"] = self.get_size(); self.d["rolled"] = True; body.hide(); self.resize(self.d["w"], 13)
        else: self.d["rolled"] = False; body.show(); self.resize(self.d["w"], self.d["h"])
        self.bar.queue_draw(); self.app.save_soon()

    def recolor(self, a, v): a.set_state(v); self.d["color"] = v.get_string(); self.dress(); self.app.save_soon()
    def front(self, a, v): on = not a.get_state().unpack(); a.set_state(GLib.Variant("b", on)); self.d["front"] = on; self.set_keep_above(on); self.app.save_soon()
    def size(self, by): self.d["size"] = max(7, min(40, self.d.get("size", 11) + by)); self.dress(); self.app.save_soon()
    def text(self): return self.buf.get_text(self.buf.get_start_iter(), self.buf.get_end_iter(), True)

    def export(self):
        def go(p):
            try:
                with open(p if os.path.splitext(p)[1] else p + ".txt", "w", encoding="utf-8") as f: f.write(self.text())
            except OSError as e: alert(self, "The note could not be exported.", e.strerror)
        file_dialog(self, save=True, title="Export Text", name=(self.text().strip().split("\n")[0][:40].replace("/", "-") or "Note") + ".txt", done=go)

    def shut(self):
        def gone(b="Delete"):
            if b == "Delete": self.app.notes.remove(self); self.destroy(); self.app.save()
        if not self.text().strip(): gone(); return
        alert(self, "Do you want to delete this note?", "It cannot be brought back.", ("Cancel", "Delete"), gone, default="Cancel")

    def data(self):
        self.d["text"] = self.text()
        self.d["x"], self.d["y"] = self.get_position()
        if not self.d.get("rolled"): self.d["w"], self.d["h"] = self.get_size()
        return self.d


class Stickies(App):
    ident, name, icon, blurb = "org.cheetah.Stickies", "Stickies", "cheetah-stickies", "Little notes on your desktop."
    help_topic = "apps"
    AUTO = os.path.join(GLib.get_user_config_dir(), "autostart", "org.cheetah.Stickies.desktop")

    @property
    def states(self): return {"at-login": os.path.exists(self.AUTO)}

    def __init__(self): super().__init__(); self.notes, self.timer, self.kept = [], 0, None

    def menus(self):
        return [("File", [("New Note", "app.new", "<Primary>n"), ("Import Text…", "app.import"), ("Export Text…", "win.export"), None, ("Delete Note…", "win.close", "<Primary>w"), None, ("Open at Login", "app.at-login")]),
                (EDIT_PLAIN[0], EDIT_PLAIN[1] + [None, spelling.menu(), ("Special Characters…", "app.characters")]),
                ("Note", [("Bigger Text", "win.bigger", "<Primary>plus"), ("Smaller Text", "win.smaller", "<Primary>minus"), None, ("Keep in Front", "win.front"), ("Roll Up", "win.roll", "<Primary>r")]), ("Color", [(c, "win.color::" + c) for c in COLORS]), HELP]

    def do_activate(self):
        if self.notes: [n.present() for n in self.notes]; return
        try:
            with open(FILE, encoding="utf-8") as f: notes = json.load(f)
        except FileNotFoundError: notes = [{"text": WELCOME, "w": 260, "h": 230}]
        except (OSError, ValueError) as e:                          # never overwrite notes that could not be read
            os.path.exists(FILE) and os.replace(FILE, FILE + ".damaged"); notes = [{"text": "The saved notes could not be read (%s). The old file was kept as %s.damaged" % (e, FILE)}]
        self.notes = [Note(self, d) for d in notes or [{}]]

    def act_new(self):
        last = self.get_active_window()
        d = {"color": last.d.get("color", "Yellow")} if isinstance(last, Note) else {}
        n = Note(self, d); self.notes.append(n); n.present()

    def act_characters(self): spawn("cheetah-characters")

    def act_import(self):
        def got(p):
            try:
                with open(p, errors="replace") as f: self.notes.append(Note(self, {"text": f.read(200000)})); self.save_soon()
            except OSError as e: alert(None, "The file could not be read.", e.strerror)
        file_dialog(self.get_active_window(), done=got)

    def act_at_login(self, on):
        if on:
            os.makedirs(os.path.dirname(self.AUTO), exist_ok=True)
            with open(self.AUTO, "w") as f: f.write("[Desktop Entry]\nType=Application\nName=Stickies\nExec=cheetah-stickies\nIcon=cheetah-stickies\n")
        elif os.path.exists(self.AUTO): os.unlink(self.AUTO)

    def save_soon(self):
        if not self.timer: self.timer = GLib.timeout_add(700, self.save)

    def save(self):
        if self.timer: GLib.source_remove(self.timer) if GLib.main_context_default().find_source_by_id(self.timer) else None
        self.timer, now = 0, json.dumps([n.data() for n in self.notes], ensure_ascii=False, indent=1)
        if now == self.kept: return False                            # a window event, but nothing to write
        os.makedirs(os.path.dirname(FILE), exist_ok=True)
        tmp = FILE + ".new"
        with open(tmp, "w", encoding="utf-8") as f: f.write(now)
        os.replace(tmp, FILE); self.kept = now
        return False

    def act_quit(self): self.save(); [n.destroy() for n in self.notes]; self.quit()
    def do_shutdown(self):
        if self.timer: self.save()
        Gtk.Application.do_shutdown(self)


def main(): run(Stickies())


if __name__ == "__main__": main()
