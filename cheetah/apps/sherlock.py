"""Sherlock: finds files by name, contents, kind, size and age, and searches the web."""
import fnmatch
import os
import threading
import time
from collections import deque

from .. import appdb
from ..config import conf
from ..ui import HELP, WINDOW, App, Gdk, Gio, GLib, Gtk, Pango, Window, alert, button, hbox, human_size, label, popup, run, scrolled, spawn, themed_icon, vbox

KINDS = {"any": None, "folder": "folder", "document": ("text/", "application/pdf", "application/msword", "application/vnd.oasis", "application/vnd.openxml", "application/rtf"), "picture": ("image/",), "music": ("audio/",), "movie": ("video/",), "archive": ("application/zip", "application/x-tar", "application/gzip", "application/x-7z", "application/vnd.rar", "application/x-compressed-tar", "application/x-xz", "application/x-bzip")}
ENGINES = {"duckduckgo": ("DuckDuckGo", "https://duckduckgo.com/?q=%s"), "wikipedia": ("Wikipedia", "https://en.wikipedia.org/w/index.php?search=%s"), "debian": ("Debian Packages", "https://packages.debian.org/search?keywords=%s"), "google": ("Google", "https://www.google.com/search?q=%s")}
SKIP = {"/proc", "/sys", "/dev", "/run"}
LIMIT = 5000


class Search:
    """Walks folders in a thread and hands over results in small batches."""

    def __init__(self, q, got, done):
        self.q, self.got, self.done, self.stop, self.n, self.seen = q, got, done, False, 0, 0
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        batch, last = [], time.monotonic()
        for hit in self.walk():
            batch.append(hit); self.n += 1
            if len(batch) >= 40 or time.monotonic() - last > .2: GLib.idle_add(self.got, self, batch); batch, last = [], time.monotonic()
            if self.n >= LIMIT or self.stop: break
        if batch: GLib.idle_add(self.got, self, batch)
        GLib.idle_add(self.done, self)

    def walk(self):
        q = self.q
        words, wild = q["name"].casefold().split(), any(c in q["name"] for c in "*?")
        text = q["text"].encode().lower() if q["text"] else None
        name, since = q["name"].casefold(), time.time() - q["days"] * 86400
        todo = deque(q["where"])                                    # level by level, so that what is near comes first
        while todo and not self.stop:
            d = todo.popleft()
            try: entries = list(os.scandir(d))
            except OSError: continue
            for e in entries:
                if self.stop: return
                self.seen += 1
                if not q["hidden"] and e.name.startswith("."): continue
                try:
                    folder = e.is_dir(follow_symlinks=False)
                    if folder and e.path not in SKIP: todo.append(e.path)
                    n = e.name.casefold()
                    if words and not (fnmatch.fnmatchcase(n, name) if wild else all(w in n for w in words)): continue
                    if text and folder: continue
                    st = e.stat(follow_symlinks=False)
                    if q["days"] and st.st_mtime < since: continue
                    if q["size"] and (folder or not (st.st_size >= q["size"] if q["size"] > 0 else st.st_size <= -q["size"])): continue
                    k = q["kind"]
                    if k == "folder" and not folder: continue
                    ctype = "inode/directory" if folder else Gio.content_type_guess(e.name, None)[0]
                    if isinstance(k, tuple) and not ctype.startswith(k): continue
                    if text and not self.contains(e.path, st, text): continue
                    yield e.path, folder, ctype, st.st_size, int(st.st_mtime)
                except OSError: continue

    def contains(self, path, st, text):
        if not 0 < st.st_size < 50 << 20 or not (st.st_mode & 0o170000) == 0o100000: return False
        with open(path, "rb") as f:
            head = f.read(65536)
            if b"\0" in head: return False                          # not text
            tail = b""
            while head:
                if self.stop: return False
                if text in (tail + head).lower(): return True
                tail, head = head[-len(text):], f.read(1 << 20)
        return False


class Sherlock_(Window):
    def __init__(self, app, places=()):
        super().__init__(app, "Sherlock", 620, 480)
        self.search, self.timer = None, 0
        self.nb = Gtk.StackSwitcher(halign=Gtk.Align.CENTER); self.stack = Gtk.Stack(); self.nb.set_stack(self.stack)
        self.stack.add_titled(self.files(places), "files", "Files"); self.stack.add_titled(self.web(), "web", "Internet")
        self.box.pack_start(vbox(self.nb, (self.stack,), spacing=8, margin=0), True, True, 0); self.nb.set_margin_top(10)
        self.connect("destroy", lambda *a: self.halt())
        self.show_all(); self.more.hide(); self.name.grab_focus(); self.selected()

    # --- files
    def files(self, places):
        self.name = Gtk.SearchEntry(placeholder_text="File name", hexpand=True); self.text = Gtk.Entry(placeholder_text="Any contents", hexpand=True)
        for e in (self.name, self.text): e.connect("activate", lambda *a: self.go())
        self.where = Gtk.ComboBoxText()
        home = GLib.get_home_dir()
        rows = [(p, os.path.basename(p) or p) for p in places if p != home] + [(home, "Home"), ("/", "Whole Disk")]
        mon = Gio.VolumeMonitor.get()
        rows += [(m.get_root().get_path(), m.get_name()) for m in mon.get_mounts() if m.get_root().get_path()]
        for p, n in rows: self.where.append(p, n)
        self.where.append("?", "Other…"); self.where.set_active(0); self.where.connect("changed", self.other)
        self.kind, self.age, self.size = Gtk.ComboBoxText(), Gtk.ComboBoxText(), Gtk.ComboBoxText()
        for k, t in (("any", "Any Kind"), ("folder", "Folders"), ("document", "Documents"), ("picture", "Pictures"), ("music", "Music"), ("movie", "Movies"), ("archive", "Archives")): self.kind.append(k, t)
        for k, t in ((0, "Any Time"), (1, "Today"), (7, "Past Week"), (31, "Past Month"), (365, "Past Year")): self.age.append(str(k), t)
        for k, t in ((0, "Any Size"), (-1000, "Under 1 KB"), (10 ** 6, "Over 1 MB"), (10 ** 8, "Over 100 MB"), (10 ** 9, "Over 1 GB")): self.size.append(str(k), t)
        self.hidden = Gtk.CheckButton(label="Hidden files")
        for c in (self.kind, self.age, self.size): c.set_active(0)
        self.btn = button("Search", self.go, default=True)
        self.more = hbox(label("Containing:"), (self.text,), self.kind, self.age, self.size, self.hidden)
        show = button("More Options", lambda: (self.more.set_visible(not self.more.get_visible()), show.set_label("Fewer Options" if self.more.get_visible() else "More Options")))
        self.store = Gtk.ListStore(Gio.Icon, str, str, str, str, str, int, float)      # icon, name, folder, size, date, path, bytes, mtime
        t = self.tree = Gtk.TreeView(model=self.store, enable_search=False)
        t.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE); t.get_selection().connect("changed", lambda *a: self.selected())
        for title, col, sort, w in (("Name", 1, 1, 210), ("Folder", 2, 2, 200), ("Size", 3, 6, 74), ("Modified", 4, 7, 150)):
            c = Gtk.TreeViewColumn(title)
            if col == 1: p = Gtk.CellRendererPixbuf(xpad=3); c.pack_start(p, False); c.add_attribute(p, "gicon", 0)
            r = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE if col < 3 else Pango.EllipsizeMode.END, xalign=1 if col == 3 else 0); c.pack_start(r, True); c.add_attribute(r, "text", col)
            c.set_sizing(Gtk.TreeViewColumnSizing.FIXED); c.set_fixed_width(w); c.set_resizable(True); c.set_expand(col < 3); c.set_sort_column_id(sort); t.append_column(c)
        t.connect("row-activated", lambda *a: self.act_open()); t.connect("button-press-event", self.press)
        t.enable_model_drag_source(Gdk.ModifierType.BUTTON1_MASK, [Gtk.TargetEntry.new("text/uri-list", 0, 0)], Gdk.DragAction.COPY); t.connect("drag-data-get", lambda w, c, d, i, tm: d.set_uris([GLib.filename_to_uri(p) for p in self.paths()]))
        self.spin, self.note = Gtk.Spinner(), label("", "aqua-small", ellipsize=Pango.EllipsizeMode.MIDDLE)
        self.show_btn = button("Show in Finder", self.act_reveal); self.open_btn = button("Open", self.act_open)
        return vbox(vbox(hbox(themed_icon("cheetah-sherlock", 40), (self.name,), label("in"), self.where, self.btn, spacing=8), hbox(show, None), self.more, spacing=8, margin=12), (scrolled(t),), hbox(self.spin, (self.note,), self.show_btn, self.open_btn, margin=10), spacing=0)

    def other(self, c):
        if c.get_active_id() != "?": return
        from ..ui import file_dialog

        def got(p): c.insert(0, p, os.path.basename(p) or p); c.set_active(0)
        c.set_active(0); file_dialog(self, folders=True, done=got)

    def go(self):
        if self.search and not self.search.stop: self.halt(); self.finished(None); return
        q = dict(name=self.name.get_text().strip(), text=self.text.get_text().strip() if self.more.get_visible() else "", where=[self.where.get_active_id()], kind=KINDS[self.kind.get_active_id() if self.more.get_visible() else "any"],
                 days=int(self.age.get_active_id()) if self.more.get_visible() else 0, size=int(self.size.get_active_id()) if self.more.get_visible() else 0, hidden=self.hidden.get_active())
        if not (q["name"] or q["text"] or q["kind"] or q["days"] or q["size"]): self.name.grab_focus(); return
        self.halt(); self.store.clear(); self.store.set_sort_column_id(-2, Gtk.SortType.ASCENDING)
        self.btn.set_label("Stop"); self.spin.start(); self.note.set_text("Searching…")
        self.search = Search(q, self.found, self.finished)

    def halt(self):
        if self.search: self.search.stop = True

    def found(self, s, rows):
        if s is not self.search or not self.get_realized(): return False
        from ..finder.model import date_text
        home = GLib.get_home_dir()
        for path, folder, ctype, size, mtime in rows:
            d = os.path.dirname(path); d = "~" + d[len(home):] if d == home or d.startswith(home + "/") else d
            self.store.append([Gio.content_type_get_icon(ctype), GLib.filename_display_name(os.path.basename(path)), d, "--" if folder else human_size(size), date_text(mtime), path, min(size, 2 ** 31 - 1), float(mtime)])
        self.note.set_text("%d found…" % len(self.store))
        return False

    def finished(self, s):
        if s is not None and s is not self.search or not self.get_realized(): return False
        self.search = None
        self.btn.set_label("Search"); self.spin.stop()
        n = len(self.store)
        self.note.set_text("Nothing was found." if not n else "%d item%s found%s" % (n, "" if n == 1 else "s", " (the first %d)" % LIMIT if n >= LIMIT else ""))
        return False

    def paths(self): m, p = self.tree.get_selection().get_selected_rows(); return [m[x][5] for x in p]

    def selected(self):
        p = self.paths(); on = bool(p)
        for b in (self.show_btn, self.open_btn): b.set_sensitive(on)
        for n in ("open", "reveal", "trash"): self.enable(n, on)
        if on: self.note.set_text(p[0])

    def act_open(self):
        for p in self.paths()[:20]:
            a = Gio.AppInfo.get_default_for_type("inode/directory" if os.path.isdir(p) else Gio.content_type_guess(p, None)[0], False)
            if a: appdb.launch(a, [p])
            else: spawn("cheetah-finder", "--reveal", p)

    def act_reveal(self): p = self.paths(); p and spawn("cheetah-finder", "--reveal", *p[:20])

    def act_trash(self):
        m, rows = self.tree.get_selection().get_selected_rows()
        for r in reversed(rows):
            try: Gio.File.new_for_path(m[r][5]).trash(None); m.remove(m.get_iter(r))
            except GLib.Error as e: alert(self, "“%s” could not be moved to the Trash." % m[r][1], e.message); break

    def act_find(self): self.stack.set_visible_child_name("files"); self.name.grab_focus()

    def press(self, w, e):
        if e.button != 3: return False
        r = w.get_path_at_pos(int(e.x), int(e.y))
        if not r: return True
        if not w.get_selection().path_is_selected(r[0]): w.set_cursor(r[0], None, False)
        popup(self, [("Open", "win.open"), ("Show in Finder", "win.reveal"), None, ("Move to Trash", "win.trash")], e)
        return True

    # --- the web
    def web(self):
        self.query = Gtk.SearchEntry(placeholder_text="Search the Internet", hexpand=True); self.query.connect("activate", lambda *a: self.surf())
        self.engine = Gtk.ComboBoxText()
        for k, (n, _) in ENGINES.items(): self.engine.append(k, n)
        self.engine.set_active_id(conf.get("sherlock", "engine", "duckduckgo")); self.engine.connect("changed", lambda c: conf.set("sherlock", "engine", c.get_active_id()))
        return vbox(None, themed_icon("internet-web-browser", 96), hbox((self.query,), self.engine, button("Search", self.surf, default=True)), label("The results open in your web browser.", "aqua-small", x=.5), None, spacing=14, margin=30)

    def surf(self):
        t = self.query.get_text().strip()
        if not t: return
        try: Gtk.show_uri_on_window(self, ENGINES[self.engine.get_active_id()][1] % GLib.uri_escape_string(t, None, True), Gtk.get_current_event_time())
        except GLib.Error as e: alert(self, "The web browser could not be opened.", e.message)


class Sherlock(App):
    ident, name, icon, blurb = "org.cheetah.Sherlock", "Sherlock", "cheetah-sherlock", "Finds things."
    help_topic = "apps"

    def __init__(self): super().__init__(Gio.ApplicationFlags.HANDLES_COMMAND_LINE)

    def menus(self):
        return [("File", [("New Search", "app.new", "<Primary>n"), None, ("Open", "win.open", "<Primary>o"), ("Show in Finder", "win.reveal", "<Primary>r"), ("Move to Trash", "win.trash", "<Primary>BackSpace"), None, ("Close", "win.close", "<Primary>w")]),
                ("Edit", [("Cut", "win.cut", "<Primary>x"), ("Copy", "win.copy", "<Primary>c"), ("Paste", "win.paste", "<Primary>v"), ("Select All", "win.select-all", "<Primary>a"), None, ("Find", "win.find", "<Primary>f")]), WINDOW, HELP]

    def act_new(self): Sherlock_(self).present()

    def do_command_line(self, cl):
        a = [os.path.join(cl.get_cwd() or "/", x) for x in cl.get_arguments()[1:] if not x.startswith("-")]
        if a or "--new-window" in cl.get_arguments() or not self.get_windows(): Sherlock_(self, [x for x in a if os.path.isdir(x)]).present()
        else: self.get_windows()[0].present()
        return 0


def main(): run(Sherlock())


if __name__ == "__main__": main()
