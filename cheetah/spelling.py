"""Spelling: a red line under the words no dictionary knows, for any text view.

Enchant looks the words up. It ships with GTK's friends on every Debian desktop and finds the
dictionaries of Hunspell, Aspell and others. It is called directly, so no binding is needed, and
without it nothing breaks: there is simply no checking."""
import ctypes
import ctypes.util
import json
import re

from gi.repository import Gdk, Gio, GLib, Gtk, Pango

from .config import conf

WORD = re.compile(r"[^\W\d_]+(?:['’][^\W\d_]+)*")
CHUNK = re.compile(r"\S+")
NOT_PROSE = re.compile(r"://|@|^www\.|[\\_\d]|\w/\w|^[/~]|^\.\w|\w\.\w")          # addresses, paths, file names, numbers with units
SLICE = 120                               # lines looked at in one go
LIMIT = 2000000                           # characters; a longer text is a log, not a letter


class _Enchant:
    def __init__(self):
        self.lib, self.dicts, self._tags = None, {}, None
        try: l = ctypes.CDLL("libenchant-2.so.2")
        except OSError: return
        P, S, Z = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_ssize_t
        self.TELL = ctypes.CFUNCTYPE(None, S, S, S, S, P)
        for name, res, *args in (("broker_init", P), ("broker_request_dict", P, P, S), ("broker_list_dicts", None, P, self.TELL, P), ("dict_check", ctypes.c_int, P, S, Z),
                                 ("dict_suggest", ctypes.POINTER(S), P, S, Z, ctypes.POINTER(ctypes.c_size_t)), ("dict_free_string_list", None, P, ctypes.POINTER(S)),
                                 ("dict_add", None, P, S, Z), ("dict_add_to_session", None, P, S, Z)):
            f = getattr(l, "enchant_" + name); f.restype, f.argtypes = res, args
            setattr(self, name, f)
        self.broker = self.broker_init()
        if self.broker: self.lib = l

    def tags(self):
        """The languages there are dictionaries for, such as en_GB."""
        if self._tags is None:
            found = set()
            if self.lib: self.broker_list_dicts(self.broker, self.TELL(lambda tag, *a: found.add(tag.decode("utf-8", "replace"))), None)
            self._tags = sorted(t for t in found if re.fullmatch(r"[a-z]{2,3}(_[A-Z]{2})?", t))
        return self._tags

    def open(self, tag):
        if tag not in self.dicts: self.dicts[tag] = self.broker_request_dict(self.broker, tag.encode()) if self.lib and tag else None
        return self.dicts[tag]


_enchant = None


def enchant():
    global _enchant
    if _enchant is None: _enchant = _Enchant()
    return _enchant


def pick(want, have, locales):
    """The dictionary to use: the one that was chosen, or the nearest to the user's language. "" if there is none."""
    if want in have: return want
    for l in locales:
        l = l.split(".")[0].split("@")[0]
        if l in ("C", "POSIX") or not l: continue
        near = [t for t in have if t.split("_")[0] == l.split("_")[0]]
        if l in near: return l
        base, _, land = l.partition("_")
        home = "en_GB" if base == "en" and land else {"en": "en_US", "pt": "pt_PT", "zh": "zh_CN"}.get(base, base + "_" + base.upper())
        if near: return home if home in near else next((t for t in near if "_" in t), near[0])
    return ""


def language(): return pick(conf.get("spelling", "language"), enchant().tags(), GLib.get_language_names())


_names = {}


def title(tag):
    """“English (United Kingdom)” for en_GB."""
    if not _names:
        _names[""] = ""
        for file, key, codes in (("iso_639-2", "639-2", ("alpha_2",)), ("iso_639-3", "639-3", ("alpha_3",)), ("iso_3166-1", "3166-1", ("alpha_2",))):
            try:
                with open("/usr/share/iso-codes/json/%s.json" % file, encoding="utf-8") as f: rows = json.load(f)[key]
            except (OSError, ValueError, KeyError): continue
            for r in rows:
                for c in codes:
                    if r.get(c): _names.setdefault(r[c], r.get("common_name") or r["name"].split(";")[0])
    lang, _, land = tag.partition("_")
    return _names.get(lang, lang) + (" (%s)" % _names.get(land, land) if land else "")


class Words:
    """What one dictionary says about words, remembered."""
    def __init__(self, tag):
        self.tag, self.d, self.seen = tag, enchant().open(tag), {}

    def right(self, word):
        w = word.replace("’", "'")
        if len(w) < 2 or w.isupper() or not w[1:].islower() and any(c.isupper() for c in w[1:]): return True       # A, NATO, cheetahWM
        if w not in self.seen: b = w.encode(); self.seen[w] = not self.d or enchant().dict_check(self.d, b, len(b)) <= 0
        return self.seen[w]

    def suggest(self, word, most=6):
        if not self.d: return []
        b, n = word.replace("’", "'").encode(), ctypes.c_size_t()
        v = enchant().dict_suggest(self.d, b, len(b), ctypes.byref(n))
        if not v: return []
        out = [v[k].decode("utf-8", "replace") for k in range(n.value)][:most]
        enchant().dict_free_string_list(self.d, v)
        return [s.replace("'", "’") for s in out] if "’" in word else out

    def accept(self, word, always):
        b = word.replace("’", "'").encode()
        if self.d: (enchant().dict_add if always else enchant().dict_add_to_session)(self.d, b, len(b))
        self.seen.clear()


_words = {}


def words(tag=None):
    tag = language() if tag is None else tag
    if tag not in _words: _words[tag] = Words(tag)
    return _words[tag]


def mistakes(text, w):
    """(start, end) of every word in the text that is not in the dictionary."""
    out = []
    for c in CHUNK.finditer(text):
        t = c.group().strip(".,;:!?()[]{}\"'“”‘’«»…*")
        if NOT_PROSE.search(t): continue
        out += [(c.start() + m.start(), c.start() + m.end()) for m in WORD.finditer(c.group()) if not w.right(m.group())]
    return out


class Checker:
    """Watches a text view. key is its setting in the group “spelling”; reads(iter) says whether the text there is prose at all."""
    all = []

    def __init__(self, view, key, reads=None):
        self.view, self.buf, self.key, self.reads = view, view.get_buffer(), key, reads or (lambda i: True)
        self.tag = self.buf.create_tag(None, underline=Pango.Underline.ERROR)
        self.timer = self.idle = 0
        self.skipped = None                                      # the line with a word that is still being typed
        self.clicked = None
        s = self.buf.get_start_iter()
        self.a, self.b = self.buf.create_mark(None, s, True), self.buf.create_mark(None, s, False)      # still to be looked at
        self.dirty = False
        self.buf.connect_after("insert-text", lambda b, i, t, n: self.touch(b.get_iter_at_offset(i.get_offset() - len(t)), i))
        self.buf.connect_after("delete-range", lambda b, i, j: self.touch(i, i))
        self.buf.connect("notify::cursor-position", lambda *x: self.moved())
        view.connect("button-press-event", self.press); view.connect_after("populate-popup", self.popup)       # after the view has put in its own
        view.connect("destroy", lambda *x: self.close())
        Checker.all.append(self)
        self.state = None
        conf.watch(self.settings); self.settings()

    def close(self):
        conf.unwatch(self.settings)
        if self in Checker.all: Checker.all.remove(self)
        for n in ("timer", "idle"):
            if getattr(self, n): GLib.source_remove(getattr(self, n)); setattr(self, n, 0)

    def settings(self):
        now = conf.get("spelling", self.key), language()
        if now != self.state: self.state = now; self.again()

    def on(self): return self.state[0] and bool(self.state[1]) and self.buf.get_char_count() < LIMIT

    def again(self):
        """Look at the whole text anew."""
        self.buf.remove_tag(self.tag, *self.buf.get_bounds())
        self.dirty = False
        if self.on(): self.touch(*self.buf.get_bounds())

    def touch(self, i, j):
        if not self.on(): return
        if not self.dirty: self.buf.move_mark(self.a, i); self.buf.move_mark(self.b, j); self.dirty = True
        else:
            if i.compare(self.buf.get_iter_at_mark(self.a)) < 0: self.buf.move_mark(self.a, i)
            if j.compare(self.buf.get_iter_at_mark(self.b)) > 0: self.buf.move_mark(self.b, j)
        if self.timer: GLib.source_remove(self.timer)
        self.timer = GLib.timeout_add(250, self.begin)

    def begin(self):
        self.timer = 0
        if not self.idle: self.idle = GLib.idle_add(self.step, priority=GLib.PRIORITY_LOW)
        return False

    def step(self):
        """Look at the next lines, then let the program breathe."""
        if not self.dirty or not self.on(): self.idle = 0; return False
        i, end = self.buf.get_iter_at_mark(self.a), self.buf.get_iter_at_mark(self.b)
        i.set_line_offset(0); j = i.copy()
        j.forward_lines(SLICE)
        done = j.compare(end) >= 0
        if done:
            j = end
            if not j.ends_line(): j.forward_to_line_end()
        self.mark(i, j)
        if done: self.dirty = False; self.idle = 0; return False
        self.buf.move_mark(self.a, j)
        return True

    def find(self, i, j):
        if hasattr(self.buf, "ensure_highlight"): self.buf.ensure_highlight(i, j)                 # so that reads() can tell code from comments
        base = i.get_offset()
        for a, b in mistakes(self.buf.get_slice(i, j, True), words()):
            x = self.buf.get_iter_at_offset(base + a)
            if self.reads(x): yield x, self.buf.get_iter_at_offset(base + b)

    def mark(self, i, j):
        self.buf.remove_tag(self.tag, i, j)
        here = self.buf.get_property("cursor-position") if self.view.has_focus() else -1
        for x, y in list(self.find(i, j)):
            if y.get_offset() == here: self.skipped = self.buf.create_mark(None, x, True); continue
            self.buf.apply_tag(self.tag, x, y)

    def moved(self):
        m, self.skipped = self.skipped, None
        if m: i = self.buf.get_iter_at_mark(m); self.buf.delete_mark(m); self.touch(i, i)

    # --- what the user can do about a word
    def next(self):
        """Select the next word that looks wrong, from the cursor on and round to the top. None if there is no such word."""
        sel = self.buf.get_selection_bounds()
        here = sel[1] if sel else self.buf.get_iter_at_mark(self.buf.get_insert())
        line, top = here.copy(), self.buf.get_start_iter()
        line.set_line_offset(0)
        for i, end, after in ((line, self.buf.get_end_iter(), here.get_offset()), (top, here, 0)):
            while i.compare(end) < 0:
                j = i.copy(); j.forward_lines(SLICE)
                hit = next(((x, y) for x, y in self.find(i, j) if x.get_offset() >= after), None)
                if hit: self.buf.select_range(*hit); self.view.scroll_to_mark(self.buf.get_insert(), .1, False, 0, 0); return hit
                if j.compare(i) <= 0: break
                i = j
        return None

    def press(self, w, e):
        self.clicked = None
        if e.button == 3:
            x, y = w.window_to_buffer_coords(Gtk.TextWindowType.TEXT, int(e.x), int(e.y))
            over, i = w.get_iter_at_location(x, y)
            self.clicked = i.get_offset()
        return False

    def word_at(self, i):
        """The marked word around a place in the text."""
        if not i.has_tag(self.tag):
            if not i.ends_tag(self.tag): return None
            i = i.copy(); i.backward_char()
        a, b = i.copy(), i.copy()
        if not a.starts_tag(self.tag): a.backward_to_tag_toggle(self.tag)
        b.forward_to_tag_toggle(self.tag)
        return a, b

    def popup(self, view, menu):
        if not isinstance(menu, Gtk.Menu): return
        sel = self.buf.get_selection_bounds()
        at = self.buf.get_iter_at_offset(self.clicked) if self.clicked is not None else sel[0] if sel else self.buf.get_iter_at_mark(self.buf.get_insert())
        self.clicked = None
        r = self.word_at(at) if self.on() else None
        if not r: return
        a, b = r[0].get_offset(), r[1].get_offset(); word = self.buf.get_text(*r, True)
        rows = [(s, lambda s=s: self.replace(a, b, s)) for s in words().suggest(word)] or [("No Guesses Found", None)]
        rows += [None, ("Ignore Spelling", lambda: self.accept(word, False)), ("Learn Spelling", lambda: self.accept(word, True)), None]
        for n, row in enumerate(rows):
            if row is None: m = Gtk.SeparatorMenuItem()
            else:
                m = Gtk.MenuItem(label=row[0], use_underline=False); m.set_sensitive(row[1] is not None)
                if row[1]: m.connect("activate", lambda w, f=row[1]: f())
            menu.insert(m, n)
        menu.show_all()

    def replace(self, a, b, new):
        i, j = self.buf.get_iter_at_offset(a), self.buf.get_iter_at_offset(b)
        self.buf.begin_user_action(); self.buf.delete(i, j); self.buf.insert(i, new); self.buf.end_user_action()

    def accept(self, word, always):
        words().accept(word, always)
        for c in list(Checker.all): c.again()


def menu():
    """The Spelling submenu of the Edit menu."""
    tags = enchant().tags()
    return ("Spelling", [("Check Spelling", "win.check-spelling", "<Primary>semicolon"), ("Check Spelling While Typing", "win.spell-typing"), None,
                         ("Language", [("Automatic", "win.spell-language::")] + ([None] + [(title(t), "win.spell-language::" + t) for t in sorted(tags, key=title)] if tags else []))])


def install(win, view, key, reads=None):
    """Give a window the actions of menu(), and check the text in view."""
    from .ui import alert
    c = Checker(view, key, reads)
    typing = Gio.SimpleAction.new_stateful("spell-typing", None, GLib.Variant("b", conf.get("spelling", key)))
    typing.connect("activate", lambda *a: conf.set("spelling", key, not conf.get("spelling", key)) or follow() or c.settings())
    lang = Gio.SimpleAction.new_stateful("spell-language", GLib.VariantType("s"), GLib.Variant("s", conf.get("spelling", "language")))
    lang.connect("activate", lambda a, v: (conf.set("spelling", "language", v.get_string()), follow(), [k.settings() for k in list(Checker.all)]))

    def follow(): typing.set_state(GLib.Variant("b", conf.get("spelling", key))); lang.set_state(GLib.Variant("s", conf.get("spelling", "language")))

    def check(*a):
        if not language(): alert(win, "There is no spelling dictionary for your language.", "Install one with Debian’s package manager, for example hunspell-en-gb, then open this program again.")
        elif not c.next(): alert(win, "No misspelt words were found.", "Language: %s" % title(language()), icon="dialog-information")
    go = Gio.SimpleAction.new("check-spelling", None); go.connect("activate", check)
    for a in (typing, lang, go): win.add_action(a)
    conf.watch(follow); win.connect("destroy", lambda *a: conf.unwatch(follow))
    return c
