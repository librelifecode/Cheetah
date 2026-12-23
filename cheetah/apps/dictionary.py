"""Dictionary: what words mean, and other words for them.

cheetah-dictionary               the window
cheetah-dictionary WORD          look a word up
cheetah-dictionary --selection   look up the text that is selected in any program

Where the answers come from is in cheetah/words.py."""
import re
import threading
from urllib.parse import unquote

from .. import words
from ..config import conf
from ..ui import App, Gdk, Gio, GLib, Gtk, HELP, Pango, WINDOW, Window, accent_rgb, button, dark, hbox, ink, label, run, scrolled, vbox

PARTS = {"n": "noun", "v": "verb", "adj": "adjective", "a": "adjective", "s": "adjective", "adv": "adverb", "r": "adverb", "noun": "noun", "verb": "verb"}


def off(): return {k for k in conf.get("dictionary", "off").split(";") if k}


class Main(Window):
    def __init__(self, app):
        super().__init__(app, "Dictionary", 640, 470)
        self.word, self.behind, self.ahead, self.turn_no, self.timer, self.filling = "", [], [], 0, 0, False
        t = self.add_toolbar()
        self.b1, self.b2 = button("◀", self.act_back), button("▶", self.act_forward); t.add_widget(hbox(self.b1, self.b2, spacing=0), "Back")
        self.pick = Gtk.ComboBoxText(); self.pick.connect("changed", lambda c: self.filling or self.look(self.word, False)); t.add_widget(self.pick, "Look In"); t.space()
        self.entry = Gtk.SearchEntry(width_chars=24); self.entry.connect("activate", lambda e: self.look(e.get_text())); self.entry.connect("changed", lambda e: self.soon()); self.entry.connect("key-press-event", self.entry_key); t.add_widget(self.entry, "Word")
        self.list = Gtk.TreeView(model=Gtk.ListStore(str), headers_visible=False, enable_search=False); self.list.append_column(Gtk.TreeViewColumn("", Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END, xpad=6), text=0)); self.list.get_style_context().add_class("sidebar")
        self.list.get_selection().connect("changed", self.chosen)
        side = scrolled(self.list, Gtk.PolicyType.NEVER); side.set_size_request(168, -1)
        self.text = Gtk.TextView(editable=False, cursor_visible=False, wrap_mode=Gtk.WrapMode.WORD_CHAR, left_margin=16, right_margin=16, top_margin=12, bottom_margin=16); self.text.get_style_context().add_class("document")
        self.text.connect("motion-notify-event", self.over); self.text.connect("button-release-event", self.click); self.text.connect("populate-popup", self.menu)
        self.offer = hbox((label("There is no dictionary on this computer. Cheetah can ask dict.org instead; that server then sees the words you look up.", "aqua-small", wrap=True, max_width_chars=58),), button("Not Now", lambda: self.answer(False)), button("Use dict.org", lambda: self.answer(True)), spacing=8, margin=8)
        body = hbox(side, Gtk.Separator(orientation=Gtk.Orientation.VERTICAL), (vbox((scrolled(self.text, Gtk.PolicyType.NEVER, corner=True),), spacing=0),), spacing=0)
        self.box.pack_start(self.offer, False, False, 0); self.box.pack_start(body, True, True, 0)
        self.buf = self.text.get_buffer(); self.tags(); conf.watch(self.settings); self.connect("destroy", lambda *a: conf.unwatch(self.settings)); self.connect("style-updated", lambda *a: self.colours())
        self.overlay.show_all(); self.settings(); self.welcome(); self.show(); self.entry.grab_focus()

    # --- how it looks
    def tags(self):
        n = conf.get("dictionary", "size"); T = lambda name, **k: self.buf.create_tag(name, **k)
        for name, k in (("head", dict(weight=700, scale=1.7, pixels_below_lines=4)), ("source", dict(scale=.85, weight=700, pixels_above_lines=16, pixels_below_lines=4)), ("kind", dict(style=Pango.Style.ITALIC, pixels_above_lines=6, pixels_below_lines=2)), ("number", dict(weight=700)), ("para", dict(pixels_below_lines=5, pixels_inside_wrap=2)), ("small", dict(scale=.85)), ("link", {})): T(name, **k)
        self.colours(); self.size(n)

    def colours(self):
        c = lambda r: Gdk.RGBA(*r, 1); t = self.buf.get_tag_table(); gray = (.62, .62, .65) if dark() else (.45, .46, .50)
        for n in ("source", "small", "kind"): t.lookup(n).set_property("foreground-rgba", c(gray))
        t.lookup("link").set_property("foreground-rgba", c((.50, .72, 1) if dark() else tuple(x * .8 for x in accent_rgb())))

    def size(self, n):
        if not hasattr(self, "css"): self.css = Gtk.CssProvider(); self.text.get_style_context().add_provider(self.css, Gtk.STYLE_PROVIDER_PRIORITY_USER)
        self.css.load_from_data(("textview { font-size: %dpt; }" % n).encode())

    def put(self, text, *tags): self.buf.insert_with_tags_by_name(self.buf.get_end_iter(), text, *tags)

    def link(self, word, *tags):
        """A word to click on; the link is found again by its marks."""
        t = self.buf.create_tag(None); t.word = " ".join(word.split()); self.made.append(t); it = self.buf.get_end_iter(); a = it.get_offset(); self.buf.insert_with_tags_by_name(it, " ".join(word.split()), "link", *tags); self.buf.apply_tag(t, self.buf.get_iter_at_offset(a), self.buf.get_end_iter())

    def clear(self):
        self.buf.set_text(""); table = self.buf.get_tag_table()
        for t in getattr(self, "made", ()): table.remove(t)
        self.made = []

    def rich(self, text, *tags):
        for n, p in enumerate(re.split(r"\{([^{}]{1,80})\}", text)): (self.link if n % 2 else self.put)(p, *tags) if p else None

    def welcome(self):
        self.clear(); names = [s.name for s in self.app.sources() if s.key not in off()]
        self.put("Dictionary\n", "head"); self.put("Type a word and press Return.\n", "para")
        self.put("\nIn any program, select a word and press Shift-⌘-D to look it up here.\n", "para") if conf.get("shortcuts", "dictionary", "Super+Shift+d") == "Super+Shift+d" else None
        self.put("\n" + ("Looks in: %s." % ", ".join(names) if names else "Nothing to look in has been chosen yet; see Preferences.") + "\n", "small")

    # --- where to look
    def settings(self):
        self.filling = True; k = self.pick.get_active_id() or ""; ss = [s for s in self.app.sources() if s.key not in off()]
        now = [("", "Everything")] + [(s.key, s.name) for s in ss]
        if now != getattr(self, "shown", None):
            self.shown = now; self.pick.remove_all()
            for i, n in now: self.pick.append(i, n if len(n) < 34 else n[:32] + "…")
        if not self.pick.set_active_id(k): self.pick.set_active_id("")
        self.filling = False
        self.offer.set_visible(not conf.get("dictionary", "asked") and not any(isinstance(s, (words.Local, words.Server)) for s in ss)); self.size(conf.get("dictionary", "size")); self.can()

    def answer(self, yes): conf.set_many("dictionary", dict(asked=True, **(dict(server=True) if yes else {}))); self.settings(); self.word and self.look(self.word, False)

    def where(self): k = self.pick.get_active_id(); return [s for s in self.app.sources() if s.key not in off() and (not k or s.key == k)]

    def soon(self):
        if self.timer: GLib.source_remove(self.timer)
        self.timer = GLib.timeout_add(140, self.suggest)

    def suggest(self):
        """Words that begin with what has been typed; only from this computer."""
        self.timer = 0; t = self.entry.get_text().strip(); ss = self.where()
        if not t: return False

        def work():
            with self.app.lock: got = sorted({w for s in ss for w in s.begin(t)}, key=lambda w: (words.fold(w), w))[:120]
            GLib.idle_add(lambda: t == self.entry.get_text().strip() and self.fill(got) and False)
        threading.Thread(target=work, daemon=True).start(); return False

    def fill(self, got):
        self.filling = True; m = self.list.get_model(); m.clear()
        for w in got: m.append([w])
        self.filling = False

    def chosen(self, sel):
        m, it = sel.get_selected()
        if it and not self.filling: self.look(m[it][0], typed=False)

    def entry_key(self, w, e):
        if e.keyval == Gdk.KEY_Down and len(self.list.get_model()): self.list.grab_focus(); self.list.set_cursor(Gtk.TreePath(0)); return True
        if e.keyval == Gdk.KEY_Escape: self.entry.set_text(""); return True

    # --- looking
    def look(self, word, remember=True, typed=True):
        word = " ".join(word.split())[:100].strip(" .,;:!?\"“”()[]")
        if not word: return
        if remember and self.word and self.word != word: self.behind.append(self.word); self.ahead.clear()
        self.word = word; self.turn_no += 1; no, ss = self.turn_no, self.where()
        if typed and self.entry.get_text() != word: self.entry.set_text(word); self.entry.set_position(-1)
        self.set_title(word); self.can()

        def work():
            got, bad = [], []
            for s in ss:
                try:
                    if isinstance(s, words.Server): got += s.define(word)
                    else:
                        with self.app.lock: got += s.define(word)
                except (words.Trouble, OSError, ValueError, words.zlib.error, words.struct.error) as e: bad.append(str(e))
            near = []
            for s in ss if not got else ():
                try:
                    with self.app.lock: near += [w for w in s.near(word) if w not in near]
                except (words.Trouble, OSError): pass
            GLib.idle_add(lambda: no == self.turn_no and self.answered(word, got, bad, near[:12]) and False)
        GLib.timeout_add(400, lambda: self.waiting(no) and False); self.answered_no = 0
        threading.Thread(target=work, daemon=True).start()

    def waiting(self, no):
        if no == self.turn_no and self.answered_no != no: self.clear(); self.put(self.word + "\n", "head"); self.put("Looking it up…", "small")

    def answered(self, word, got, bad, near):
        self.answered_no = self.turn_no; self.clear()
        self.put((got[0].word if got and got[0].word.casefold() == word.casefold() else word) + "\n", "head")
        last = None
        for e in got:
            if e.source != last: self.put(e.source.upper() + "\n", "source"); last = e.source
            (self.thesaurus if e.kind == "thesaurus" else self.definition)(e)
        if not got:
            self.put("Nothing was found." + ("" if bad or self.where() else " Nothing to look in is chosen in Preferences.") + "\n", "para")
            if near:
                self.put("Did you mean ", "para")
                for n, w in enumerate(near): self.put(" or " if n == len(near) - 1 and n else ", " if n else "", "para"); self.link(w, "para")
                self.put("?\n", "para")
        for b in bad: self.put("\n%s\n" % b, "small")
        self.buf.place_cursor(self.buf.get_start_iter()); self.text.scroll_to_iter(self.buf.get_start_iter(), 0, True, 0, 0)

    def definition(self, e):
        lines = words.paragraphs(e.text); part = None
        if lines and words.fold(lines[0][1]) == words.fold(e.word): lines = lines[1:]
        low = min((n for n, _ in lines), default=0)
        for n, t in lines:
            m = re.match(r"(?:(n|v|adj|adv|s|r|a)\s+)?(\d+|[a-z])?\s*([.:)])\s+(.*)", t, re.S)
            if m and (m[1] or m[2]):
                if m[1] and m[1] != part: part = m[1]; self.put(PARTS.get(part, part) + "\n", "kind")
                self.put("%s  " % (m[2] or "1"), "number", "para", self.indent(1)); t = m[4]
            tag = self.indent(min(4, (n - low) // 3) if not m else 1); small = ("small",) if t.startswith("[") and t.endswith("]") else ()
            self.rich(t + "\n", "para", tag, *small)

    def indent(self, k):
        name = "in%d" % k
        if not self.buf.get_tag_table().lookup(name): self.buf.create_tag(name, left_margin=16 + 14 * k)
        return name

    def thesaurus(self, e):
        n, last = 0, None
        for kind, by in e.text:
            if kind != last: self.put(PARTS.get(kind, kind) + "\n", "kind"); last, n = kind, 0
            n += 1; self.put("%d  " % n, "number", "para", self.indent(1))
            for k, (how, ws) in enumerate(by.items()):
                if k: self.put("; ", "para")
                if how: self.put(how + ": ", "small")
                for j, w in enumerate(ws): self.put(", " if j else "", "para"); self.link(w, "para")
            self.put("\n", "para")

    # --- the pointer
    def at(self, e):
        x, y = self.text.window_to_buffer_coords(Gtk.TextWindowType.WIDGET, int(e.x), int(e.y)); got = self.text.get_iter_at_location(x, y); it = got[1] if isinstance(got, tuple) else got
        return (next((t.word for t in it.get_tags() if hasattr(t, "word")), None) if not isinstance(got, tuple) or got[0] else None), it

    def over(self, w, e):
        win = w.get_window(Gtk.TextWindowType.TEXT); win.set_cursor(Gdk.Cursor.new_from_name(w.get_display(), "pointer" if self.at(e)[0] else "text"))

    def click(self, w, e):
        word = self.at(e)[0]
        if e.button == 1 and word and not self.buf.get_has_selection(): self.look(word)

    def menu(self, w, m):
        b = self.buf.get_selection_bounds(); t = " ".join(self.buf.get_text(*b, False).split()) if b else ""
        if not t or len(t) > 60: return
        i = Gtk.MenuItem(label="Look Up “%s”" % t, use_underline=False); i.connect("activate", lambda *a: self.look(t)); m.prepend(Gtk.SeparatorMenuItem()); m.prepend(i); m.show_all()

    # --- actions
    def can(self):
        for n, b, on in (("back", self.b1, self.behind), ("forward", self.b2, self.ahead)): self.enable(n, bool(on)); b.set_sensitive(bool(on))

    def step(self, a, b):
        if a: b.append(self.word); self.look(a.pop(), False)
    def act_back(self): self.step(self.behind, self.ahead)
    def act_forward(self): self.step(self.ahead, self.behind)
    def act_find(self):
        if not self.toolbar.get_visible(): self.toggle_toolbar()
        self.entry.grab_focus()
    def act_bigger(self): conf.set("dictionary", "size", min(24, conf.get("dictionary", "size") + 1)); self.settings()
    def act_smaller(self): conf.set("dictionary", "size", max(7, conf.get("dictionary", "size") - 1)); self.settings()


class Options(Window):
    def __init__(self, app):
        super().__init__(app, "Dictionary Preferences", resizable=False)
        v = vbox(label("Look in:", "aqua-strong"), spacing=6, margin=20)
        for s in app.found:
            c = Gtk.CheckButton(label=s.name, active=s.key not in off()); c.connect("toggled", lambda c, k=s.key: self.keep(k, c.get_active())); v.pack_start(c, False, False, 0)
        self.on = Gtk.CheckButton(label="A dictionary server:", active=conf.get("dictionary", "server")); self.host = Gtk.Entry(text=conf.get("dictionary", "host"), width_chars=22)
        self.db = Gtk.ComboBoxText(); self.db.append("*", "All its dictionaries"); k = conf.get("dictionary", "database")
        if k != "*": self.db.append(k, k)
        self.db.set_active_id(k); self.db.connect("changed", lambda c: c.get_active_id() and conf.set("dictionary", "database", c.get_active_id()))
        self.on.connect("toggled", lambda *a: self.server()); self.host.connect("activate", lambda *a: self.server()); self.host.connect("focus-out-event", lambda *a: self.server() and False)
        self.note = label("", "aqua-small", wrap=True, max_width_chars=52)
        v.pack_start(hbox(self.on, self.host), False, False, 0); h = hbox(label("Use:"), self.db); h.set_margin_start(22); v.pack_start(h, False, False, 0); v.pack_start(self.note, False, False, 0)
        v.pack_start(label("The server is told every word you look up, and the connection is not encrypted. dict.org is free to use.\n\nDictionaries that need no server are in Debian’s packages dict-wn (English), dict-gcide (English, with origins) and dict-freedict-… (from one language to another).", "aqua-small", "dim-label", wrap=True, max_width_chars=52), False, False, 6)
        self.box.pack_start(v, True, True, 0); self.show_all(); self.asked = None; self.server()

    def keep(self, key, on): s = off(); (s.discard if on else s.add)(key); conf.set("dictionary", "off", ";".join(sorted(s))); self.app.told()

    def server(self):
        on, host = self.on.get_active(), self.host.get_text().strip() or "dict.org"
        for w in (self.host, self.db): w.set_sensitive(on)
        if (on, host) == self.asked: return
        first, self.asked = self.asked is None, (on, host)
        if not first: conf.set_many("dictionary", dict(server=on, host=host, asked=True)); self.app.told()
        if not on: self.note.set_text(""); return

        def work():
            try: dbs, bad = words.Server(host).databases(), ""
            except words.Trouble as e: dbs, bad = [], str(e)

            def done():
                if self.asked != (on, host) or not self.note.get_parent(): return False
                self.note.set_text(bad); keep = conf.get("dictionary", "database")
                if dbs:
                    self.db.remove_all(); self.db.append("*", "All its dictionaries")
                    for k, n in dbs[:200]: self.db.append(k, n if len(n) < 50 else n[:48] + "…")
                    if not self.db.set_active_id(keep): self.db.set_active_id("*")
                return False
            GLib.idle_add(done)
        threading.Thread(target=work, daemon=True).start()


class Dictionary(App):
    ident, name, icon, blurb, has_preferences, help_topic = "org.cheetah.Dictionary", "Dictionary", "cheetah-dictionary", "What words mean, and other words for them.", True, "dictionary"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE); self.window = self.options = self.found = None; self.lock = threading.Lock()

    def menus(self):
        return [("File", [("Close", "win.close", "<Primary>w")]), ("Edit", [("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a"), None, ("Look Up a Word", "win.find", "<Primary>f")]),
                ("View", [("Bigger", "win.bigger", "<Primary>plus"), ("Smaller", "win.smaller", "<Primary>minus"), None, ("Show or Hide Toolbar", "win.toggle-toolbar", "<Primary><Alt>t")]), ("Go", [("Back", "win.back", "<Primary>bracketleft"), ("Forward", "win.forward", "<Primary>bracketright")]), WINDOW, HELP]

    def sources(self):
        if self.found is None: self.found = words.installed()
        return self.found + ([words.Server(conf.get("dictionary", "host"), conf.get("dictionary", "database"))] if conf.get("dictionary", "server") else [])

    def told(self): self.window and self.window.settings()

    def do_command_line(self, cl):
        args = cl.get_arguments()[1:]
        if not self.window: self.window = Main(self); self.window.connect("destroy", lambda *a: setattr(self, "window", None))
        if "--selection" in args: Gtk.Clipboard.get(Gdk.SELECTION_PRIMARY).request_text(lambda c, t: t and t.strip() and self.window and self.window.look(t.strip().split("\n")[0]))
        w = " ".join(a for a in args if not a.startswith("--"))
        m = re.match(r"dict:(?://[^/]*/)?(?:[dm]:)?([^:]+)", w)
        if m: w = unquote(m[1])
        if w: self.window.look(w)
        self.window.present_with_time(Gtk.get_current_event_time()); return 0

    def act_preferences(self):
        self.sources()
        if not self.options: self.options = Options(self); self.options.connect("destroy", lambda *a: setattr(self, "options", None))
        self.options.present()


def main(): run(Dictionary())


if __name__ == "__main__": main()
