"""Clipboard history: what was copied before, to paste it once more.

It lives in the shell, and only in memory unless told otherwise. What a password manager
marks as secret is never kept. When the program that copied something quits, the history
goes on offering it, so that it can still be pasted."""
import base64
import hashlib
import json
import os
import time

from .. import carry, clip, x11
from ..config import conf
from ..ui import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, button, hbox, human_size, label, scrolled, vbox

MAX_TEXT, MAX_PICTURE = 2 << 20, 32 << 20
MAX_KEPT = 48 << 20                                                 # of all of it, when the desktop is reloaded
SECRET = ("x-kde-passwordManagerHint", "application/x-nspasteboard-concealed-type")
TERMINALS = ("terminal", "konsole", "xterm", "urxvt", "kitty", "alacritty", "wezterm", "tilix", "terminator", "foot", "ghostty")


class Entry:
    """One thing that was copied: kind is text, files or picture; formats is {target: bytes}."""

    def __init__(self, kind, formats, text, source="", when=None):
        self.kind, self.formats, self.text, self.source, self.when = kind, formats, text, source, when or time.time()
        self.key = kind + hashlib.sha1(formats.get("image/png") if kind == "picture" else text.encode()).hexdigest()
        self.thumb = None

    def title(self):
        """The first words, on one line."""
        if self.kind == "picture": return self.text
        if self.kind == "files":
            names = [os.path.basename(t.rstrip("/")) or t for t in self.text.split("\n")]
            return names[0] if len(names) == 1 else "%s and %d more" % (names[0], len(names) - 1)
        return " ".join(self.text[:400].split()) or "(blank)"

    def note(self):
        n = len(self.text)
        what = {"text": "%d character%s" % (n, "" if n == 1 else "s"), "files": "File" if "\n" not in self.text else "Files", "picture": "Picture"}[self.kind]
        return " · ".join(filter(None, (what, self.source, ago(self.when))))

    def icon(self):
        if self.kind == "picture" and not self.thumb:
            try:
                l = GdkPixbuf.PixbufLoader(); l.connect("size-prepared", lambda l, w, h: l.set_size(*(max(1, round(v * min(1, 40 / w, 30 / h))) for v in (w, h))))
                l.write(self.formats["image/png"]); l.close(); self.thumb = l.get_pixbuf()
            except GLib.Error: pass
        if self.thumb: return self.thumb
        if self.kind == "files":
            first = self.text.split("\n")[0]
            return self.look(Gio.ThemedIcon.new("folder") if os.path.isdir(first) else Gio.content_type_get_icon(Gio.content_type_guess(first, None)[0]))
        return self.look(Gio.ThemedIcon.new("text-x-generic" if self.kind == "text" else "image-x-generic"))

    def look(self, gicon):
        info = Gtk.IconTheme.get_default().lookup_by_gicon(gicon, 30, Gtk.IconLookupFlags.FORCE_SIZE)
        try: self.thumb = info.load_icon() if info else None
        except GLib.Error: self.thumb = None
        return self.thumb


def ago(t):
    m = int((time.time() - t) / 60)
    return "Just now" if m < 1 else "%d min ago" % m if m < 60 else "%d hr ago" % (m // 60) if m < 1440 else time.strftime("%b %-d", time.localtime(t))


class History:
    def __init__(self, shell):
        self.shell, self.entries, self.mine, self.current, self.turn, self.picker, self.saver = shell, [], False, None, 0, None, 0
        self.file = os.path.join(GLib.get_user_data_dir(), "cheetah", "clipboard.json")
        self.board = Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)
        self.board.connect("owner-change", self.changed)
        conf.watch(self.settings)
        self.load(); front = self.unkeep(); self.settings()
        if front and self.on:                                            # it was on the clipboard: see whether it still is
            turn = self.turn
            self.board.request_contents(Gdk.Atom.intern("TARGETS", False), lambda b, s: self.read() if s and s.get_length() > 0 else self.turn == turn and self.offer(front))
        elif self.on: self.read()

    def settings(self):
        self.on = conf.get("clipboard", "history")
        if not self.on: self.clear()
        elif len(self.entries) > self.size(): del self.entries[self.size():]
        if not conf.get("clipboard", "keep") and os.path.exists(self.file): os.unlink(self.file)

    def size(self): return max(1, conf.get("clipboard", "size"))

    # --- watching
    def changed(self, board, e):
        self.turn += 1
        if not self.on or self.mine: return
        if e.reason in (Gdk.OwnerChange.DESTROY, Gdk.OwnerChange.CLOSE):
            if self.current: self.offer(self.current)                    # the program has quit: keep what it had copied
            return
        self.current = None
        if e.owner or e.reason != Gdk.OwnerChange.NEW_OWNER: GLib.timeout_add(60, self.read, self.turn)      # some programs copy the same thing in two goes

    def read(self, turn=None):
        """Ask the owner for its formats, then for the best of them."""
        if turn is not None and turn != self.turn or self.mine: return False
        turn = self.turn
        w = self.shell.screen.get_active_window()
        source = self.shell.app_name(w) if w else ""

        def ask(target, limit, then):
            def got(board, sel):
                if turn != self.turn: return
                n = sel.get_length() if sel else -1
                then(sel.get_data() if 0 < n <= limit else None)
            self.board.request_contents(Gdk.Atom.intern(target, False), got)

        def targets(board, sel):
            if turn != self.turn or not sel: return
            # Only ever on a real list. With nothing on the clipboard, or nobody to answer, get_targets
            # leaves its count unset, and with PyGObject 3.58 (Gentoo's) that crashes the whole shell.
            if sel.get_length() <= 0 or sel.get_format() != 32 or sel.get_data_type().name() != "ATOM": return
            ok, atoms = sel.get_targets()
            have = [a.name() for a in atoms] if ok and atoms else []
            if any(s in have for s in SECRET): return
            if clip.COPIED in have or "text/uri-list" in have and "text/html" not in have:
                t = clip.COPIED if clip.COPIED in have else "text/uri-list"
                ask(t, MAX_TEXT, lambda b: b and self.files(b, t, source))
            elif any(t in have for t in clip.TEXT):
                t = next(t for t in clip.TEXT if t in have)

                def text(b):
                    if not b: return
                    s = b.decode("utf-8" if t.startswith(("UTF8", "text/plain;")) else "latin-1", "replace").rstrip("\0")
                    if not s: return
                    f = clip.text_formats(s)
                    if "text/html" in have: ask("text/html", MAX_TEXT, lambda h: self.add(Entry("text", {**f, **({"text/html": bytes(h)} if h else {})}, s, source)))
                    else: self.add(Entry("text", f, s, source))
                ask(t, MAX_TEXT, text)
            elif "image/png" in have: ask("image/png", MAX_PICTURE, lambda b: b and self.picture(bytes(b), source))
        self.board.request_contents(Gdk.Atom.intern("TARGETS", False), targets)
        return False

    def files(self, b, target, source):
        rows = [r for r in b.decode("utf-8", "replace").replace("\r", "").split("\n") if r and not r.startswith("#")]
        if target == clip.COPIED:
            if rows[:1] == ["cut"]: return                               # moving happens once
            rows = rows[1:]
        if rows: s = "\n".join(Gio.File.new_for_uri(u).get_path() or u for u in rows); self.add(Entry("files", clip.file_formats(rows, s), s, source))

    def picture(self, b, source):
        w, h = int.from_bytes(b[16:20], "big"), int.from_bytes(b[20:24], "big")
        self.add(Entry("picture", {"image/png": b}, "%d × %d, %s" % (w, h, human_size(len(b))), source))

    def add(self, e):
        self.current = e
        self.entries = [e] + [x for x in self.entries if x.key != e.key][:self.size() - 1]
        self.save_soon()

    # --- giving back
    def offer(self, e):
        self.mine, self.current = True, e
        clip.offer(e.formats, self.lost)

    def lost(self): self.mine = False

    def use(self, e, window=None):
        """Put an entry on the clipboard and, if wanted, paste it into the window that was in front."""
        e.when = time.time()
        self.add(e); self.offer(e)
        if not window or not conf.get("clipboard", "paste"): return
        xid, t = window.get_xid(), Gdk.CURRENT_TIME
        window.activate(self.shell.dialogs.x11_time() or t)
        name = (window.get_class_group_name() or "").lower()
        combo = ("Control_L", "Shift_L", "v") if any(n in name for n in TERMINALS) else ("Control_L", "v")

        def paste(tries=[0]):
            tries[0] += 1
            if (x11.get(x11.root, "_NET_ACTIVE_WINDOW") or [0])[0] == xid: GLib.timeout_add(60, lambda: x11.press(*combo) and False); return False
            return tries[0] < 20
        GLib.timeout_add(40, paste)

    def remove(self, e):
        self.entries = [x for x in self.entries if x is not e]
        if self.current is e:
            self.current = None
            if self.mine: self.board.set_text("", -1); self.board.clear()
        self.save_soon()

    def clear(self):
        for e in list(self.entries): self.remove(e)

    # --- between sessions: only the words, and only if asked to
    def load(self):
        if not conf.get("clipboard", "keep"): return
        try:
            with open(self.file) as f: self.entries = [Entry("text", clip.text_formats(d["text"]), d["text"], d.get("source", ""), d.get("when")) for d in json.load(f)][:self.size()]
        except (OSError, ValueError, KeyError, TypeError): pass

    def keep(self):
        """For the shell that replaces this one."""
        if self.saver: GLib.source_remove(self.saver); self.save()
        if not self.on: return
        rows, room = [], MAX_KEPT
        for e in self.entries:
            room -= sum(map(len, e.formats.values()))
            if room < 0: break
            rows.append(dict(kind=e.kind, formats={k: base64.b64encode(v).decode() for k, v in e.formats.items()}, text=e.text, source=e.source, when=e.when))
        carry.put("clipboard", dict(entries=rows, front=bool(self.current and self.entries and self.current is self.entries[0])))

    def unkeep(self):
        """What the shell before this one knew. Gives the entry that was on the clipboard."""
        d = carry.take("clipboard")
        if not d: return None
        try: self.entries = [Entry(r["kind"], {k: base64.b64decode(v) for k, v in r["formats"].items()}, r["text"], r["source"], r["when"]) for r in d["entries"]]
        except (KeyError, TypeError, ValueError): return None
        return self.entries[0] if self.entries and d.get("front") else None

    def save_soon(self):
        if conf.get("clipboard", "keep") and not self.saver: self.saver = GLib.timeout_add_seconds(2, self.save)

    def save(self):
        self.saver = 0
        if not conf.get("clipboard", "keep"): return False
        try:
            os.makedirs(os.path.dirname(self.file), mode=0o700, exist_ok=True)
            with open(os.open(self.file + ".new", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
                json.dump([dict(text=e.text, source=e.source, when=e.when) for e in self.entries if e.kind == "text" and len(e.text) < 100000], f)
            os.replace(self.file + ".new", self.file)
        except OSError as e: print("clipboard:", e)
        return False

    def open(self):
        if not self.picker: self.picker = Picker(self)
        self.picker.open()


class Picker(Gtk.Window):
    """The history as a list. Type to search, Return pastes."""

    def __init__(self, history):
        super().__init__(title="Clipboard", type_hint=Gdk.WindowTypeHint.DIALOG, skip_taskbar_hint=True, window_position=Gtk.WindowPosition.CENTER)
        self.h, self.before, self.shown = history, None, []
        self.set_default_size(460, 380)
        self.entry = Gtk.SearchEntry(placeholder_text="Search what was copied")
        self.store = Gtk.ListStore(GdkPixbuf.Pixbuf, str)
        self.tree = Gtk.TreeView(model=self.store, headers_visible=False, enable_search=False)
        c = Gtk.TreeViewColumn()
        i = Gtk.CellRendererPixbuf(width=48, ypad=3); c.pack_start(i, False); c.add_attribute(i, "pixbuf", 0)
        t = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.END); c.pack_start(t, True); c.add_attribute(t, "markup", 1)
        self.tree.append_column(c); self.tree.connect("row-activated", lambda *a: self.go())
        self.empty = label("", "aqua-small", "dim-label", x=0)
        self.clear, self.ok = button("Clear All", self.clear_all), button("Paste", self.go, default=True)
        self.add(vbox(self.entry, (scrolled(self.tree, h=Gtk.PolicyType.NEVER, frame=True),), self.empty, hbox(self.clear, None, button("Cancel", self.hide), self.ok), spacing=10, margin=14))
        self.entry.connect("search-changed", lambda e: self.fill()); self.entry.connect("activate", lambda e: self.go())
        self.connect("key-press-event", self.key); self.connect("delete-event", lambda *a: self.hide_on_delete())
        self.connect("focus-out-event", lambda *a: GLib.timeout_add(120, lambda: self.hide() and False if not self.is_active() else False))

    def open(self):
        if self.is_active(): self.hide(); return
        self.before = self.h.shell.screen.get_active_window()
        self.entry.set_text(""); self.ok.set_label("Paste" if conf.get("clipboard", "paste") else "Copy")
        self.fill(); self.show_all()
        self.present_with_time(Gtk.get_current_event_time() or self.h.shell.dialogs.x11_time())
        self.entry.grab_focus()

    def fill(self, at=0):
        t = self.entry.get_text().casefold()
        self.shown = [e for e in self.h.entries if all(w in (e.text + " " + e.source).casefold() for w in t.split())]
        self.store.clear()
        for e in self.shown: self.store.append((e.icon(), "%s\n<small><span alpha='60%%'>%s</span></small>" % (GLib.markup_escape_text(e.title()), GLib.markup_escape_text(e.note()))))
        self.empty.set_text("The clipboard history is switched off in System Preferences, General." if not self.h.on else "Nothing has been copied yet." if not self.h.entries else "Nothing found." if not self.shown else
                            "Return pastes. Shift-Return pastes without fonts and colors. Delete removes an item.")
        for b in (self.ok,): b.set_sensitive(bool(self.shown))
        self.clear.set_sensitive(bool(self.h.entries))
        if self.shown: self.tree.set_cursor(min(at, len(self.shown) - 1)); self.tree.scroll_to_cell(min(at, len(self.shown) - 1))

    def row(self):
        p, _ = self.tree.get_cursor()
        return p.get_indices()[0] if p else None

    def key(self, w, e):
        k, n = e.keyval, self.row()
        if k == Gdk.KEY_Escape: self.hide(); return True
        if k in (Gdk.KEY_Return, Gdk.KEY_KP_Enter) and e.state & Gdk.ModifierType.SHIFT_MASK: self.go(True); return True
        if k in (Gdk.KEY_Down, Gdk.KEY_Up, Gdk.KEY_Page_Down, Gdk.KEY_Page_Up) and self.entry.has_focus() and n is not None:
            n += {Gdk.KEY_Down: 1, Gdk.KEY_Up: -1, Gdk.KEY_Page_Down: 6, Gdk.KEY_Page_Up: -6}[k]
            n = max(0, min(len(self.shown) - 1, n)); self.tree.set_cursor(n); self.tree.scroll_to_cell(n); return True
        if k == Gdk.KEY_Delete and n is not None and (not self.entry.has_focus() or self.entry.get_position() == len(self.entry.get_text())):
            self.h.remove(self.shown[n]); self.fill(n); return True
        return False

    def clear_all(self): self.h.clear(); self.fill()

    def go(self, plain=False):
        n = self.row()
        if n is None or n >= len(self.shown): self.get_display().beep(); return
        e = self.shown[n]
        if plain and e.kind != "picture": e = Entry("text", clip.text_formats(e.text), e.text, e.source)
        self.hide(); self.h.use(e, self.before)
