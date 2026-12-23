"""Show Info, View Options, Connect to Server, Go to Folder and renaming many."""
import grp
import os
import pwd
import re
import stat
import threading

from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, Pango, alert, button, hbox, human_size, label, scrolled, themed_icon, vbox
from . import images, ops
from .model import ATTRS, Item, date_text, file_for, icon_of, scheme, title_of, volumes

_open = {}


def item_for(uri):
    s = scheme(uri)
    if s in ("computer", "applications", "favorites"): return None
    if uri == "file:///": return volumes()[0]
    f = file_for(uri)
    try: return Item.from_info(f, f.query_info(ATTRS, Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, None))
    except GLib.Error: return None


def show_info(app, item):
    if item.uri in _open: _open[item.uri].present(); return
    _open[item.uri] = Info(app, item)


class Info(Gtk.Window):
    def __init__(self, app, item):
        super().__init__(title="%s Info" % item.name, type_hint=Gdk.WindowTypeHint.UTILITY, resizable=False)
        app.add_window(self)
        self.app, self.item, self.cancel, self.fill_ = app, item, Gio.Cancellable(), True
        self.set_skip_taskbar_hint(True)
        head = hbox(spacing=12)
        pic = Gtk.Image(); pic.set_from_surface(images.icon_surface(item.icon, 48, self.get_scale_factor()))
        head.pack_start(pic, False, False, 0)
        if item.renamable:
            self.name = Gtk.Entry(text=item.info.get_edit_name(), valign=Gtk.Align.CENTER)
            self.name.connect("activate", lambda e: self.rename()); self.name.connect("focus-out-event", lambda *a: self.rename() and False)
            head.pack_start(self.name, True, True, 0)
        else: head.pack_start(label(item.name, "aqua-strong", wrap=True, max_width_chars=24), True, True, 0)
        self.stack = Gtk.Stack(homogeneous=False)
        self.pick = Gtk.ComboBoxText()
        for key, title, make in (("general", "General Information", self.general), ("open", "Open with Application", self.open_with), ("preview", "Preview", self.preview), ("access", "Privileges", self.access)):
            w = make()
            if w: self.pick.append(key, title); self.stack.add_named(w, key)
        self.pick.set_active(0)
        self.pick.connect("changed", lambda c: self.stack.set_visible_child_name(c.get_active_id()))
        v = vbox(head, self.pick, Gtk.Separator(), self.stack, spacing=12, margin=14)
        v.set_size_request(300, -1)
        self.add(v)
        self.connect("destroy", self._gone)
        self.connect("key-press-event", lambda w, e: (e.keyval == Gdk.KEY_Escape or e.keyval == Gdk.KEY_w and e.state & Gdk.ModifierType.CONTROL_MASK) and (self.destroy() or True))
        self.show_all()

    def _gone(self, *a): self.cancel.cancel(); _open.pop(self.item.uri, None)

    def rename(self):
        t = self.name.get_text().strip()
        if not t or t == self.item.name: return
        f = ops.rename(self.item.file, t, self)
        if f:
            _open.pop(self.item.uri, None)
            n = item_for(f.get_uri())
            if n: self.item = n; self.set_title("%s Info" % n.name)
            _open[self.item.uri] = self
        else: self.name.set_text(self.item.name)

    def grid(self, rows):
        g = Gtk.Grid(column_spacing=8, row_spacing=5)
        out = {}
        for n, (k, v) in enumerate(r for r in rows if r and r[1] is not None):
            g.attach(label(k + ":", "aqua-small", x=1, yalign=0), 0, n, 1, 1)
            out[k] = l = label(v, "aqua-small", wrap=True, max_width_chars=30, select=True); l.set_line_wrap_mode(Pango.WrapMode.WORD_CHAR); l.set_can_focus(False)
            g.attach(l, 1, n, 1, 1)
        return g, out

    # --- pages
    def general(self):
        i = self.item
        inf = i.info
        where = i.file.get_parent().get_parse_name() if i.file.get_parent() else None
        if i.uri.startswith("trash:"):
            o = inf.get_attribute_byte_string("trash::orig-path") if inf else None
            where = "Trash" + (" (from %s)" % os.path.dirname(o) if o else "")
        t = lambda k: date_text(inf.get_attribute_uint64(k)) if inf and inf.get_attribute_uint64(k) else None
        if i.mount or i.volume or i.uri == "file:///":
            return self.disk()
        orig = None
        if i.link: orig = inf.get_symlink_target() + ("  (missing)" if i.broken else "")
        g, ls = self.grid([("Kind", i.kind() + (" to " + Gio.content_type_get_description(i.ctype).lower() if i.link and not i.is_dir and not i.broken else "")),
                           ("Type", i.ctype or None), ("Size", "Calculating…" if i.is_dir and not i.link else "%s (%s bytes)" % (i.size_text(), format(max(i.size, 0), ","))),
                           ("Where", where), ("Original", orig), ("Created", t("time::created")), ("Modified", t("time::modified")), ("Opened", t("time::access"))])
        if i.is_dir and not i.link and i.real: self.measure(ls["Size"])
        return g

    def disk(self):
        i, vals = self.item, {}
        if i.mount or i.uri == "file:///":
            try:
                f = i.file.query_filesystem_info("filesystem::*", None)
                size, free = f.get_attribute_uint64("filesystem::size"), f.get_attribute_uint64("filesystem::free")
                vals = {"Format": f.get_attribute_string("filesystem::type"), "Capacity": human_size(size), "Available": human_size(free), "Used": human_size(size - free)}
                self.frac = (size - free) / size if size else 0
            except GLib.Error: pass
        g, _ = self.grid([("Kind", "Volume"), ("Where", i.file.get_parse_name() if i.mount or i.uri == "file:///" else "Not mounted")] + list(vals.items()))
        if vals:
            b = Gtk.LevelBar(value=self.frac); b.set_margin_top(6)
            g.attach(b, 0, 10, 2, 1)
        return g

    def measure(self, lab):
        """Add up a folder in the background."""
        done = threading.Event()
        tot = [0, 0]

        def walk():
            stack = [self.item.path] if self.item.path else []
            fs = os.lstat(self.item.path).st_dev if self.item.path else None
            while stack and not self.cancel.is_cancelled():
                try:
                    with os.scandir(stack.pop()) as it:
                        for e in it:
                            try: st = e.stat(follow_symlinks=False)
                            except OSError: continue
                            tot[1] += 1
                            if e.is_dir(follow_symlinks=False):
                                if st.st_dev == fs: stack.append(e.path)
                            else: tot[0] += st.st_size
                except OSError: pass
            done.set()

        def show():
            if self.cancel.is_cancelled(): return False
            fin = done.is_set()
            lab.set_text("%s for %s%s" % (human_size(tot[0]), ops.plural(tot[1], "item"), "" if fin else "…"))
            return not fin
        threading.Thread(target=walk, daemon=True).start()
        GLib.timeout_add(200, show)

    def open_with(self):
        i = self.item
        if i.is_dir or i.app or not i.real or not i.ctype: return None
        apps = Gio.AppInfo.get_recommended_for_type(i.ctype) or []
        cur = Gio.AppInfo.get_default_for_type(i.ctype, False)
        if cur and all(a.get_id() != cur.get_id() for a in apps): apps.insert(0, cur)
        c = Gtk.AppChooserButton(content_type=i.ctype, show_default_item=True, show_dialog_item=True)

        def change():
            a = c.get_app_info()
            if not a: return
            try: a.set_as_default_for_type(i.ctype); done.set_text("Documents of this kind now open with %s." % a.get_name())
            except GLib.Error as e: alert(self, "The application could not be changed.", e.message)
        done = label("", "aqua-small", wrap=True, max_width_chars=38)
        return vbox(label("Open documents like this with:", "aqua-small"), c, label("Kind: " + i.kind(), "aqua-small", wrap=True, max_width_chars=38), hbox(None, button("Change All…", change)), done, spacing=10)

    def preview(self):
        i = self.item
        pic = Gtk.Image(); pic.set_size_request(-1, 200)

        def paint():
            pb = images.thumbnail(i, 256, paint)
            pic.set_from_pixbuf(pb) if pb else pic.set_from_surface(images.icon_surface(i.icon, 128, self.get_scale_factor()))
        paint()
        from . import ops
        if i.path and i.ctype in ops.ARCHIVES:
            from .peek import archive_peek
            from ..ui import vbox
            return vbox(pic, archive_peek(i.path, 260), spacing=8)
        return pic

    # --- owner, group and everyone
    LEVELS = (("Read & Write", 6), ("Read only", 4), ("Write only", 2), ("None", 0))

    def access(self):
        i = self.item
        if not i.path or not i.real or i.link: return None
        try: st = os.stat(i.path)
        except OSError: return None
        mine = st.st_uid == os.getuid()
        who = lambda fn, n: self._try(fn, n)
        g = Gtk.Grid(column_spacing=10, row_spacing=8)
        self.boxes = []
        for n, (title, name, shift) in enumerate((("Owner", who(lambda u: pwd.getpwuid(u).pw_name, st.st_uid), 6), ("Group", None, 3), ("Everyone", "", 0))):
            g.attach(label(title + ":", "aqua-small", x=1), 0, n, 1, 1)
            if title == "Group":
                c = Gtk.ComboBoxText(sensitive=mine)
                here = who(lambda u: grp.getgrgid(u).gr_name, st.st_gid)
                names = [here] + sorted({who(lambda u: grp.getgrgid(u).gr_name, x) for x in os.getgroups()} - {here})
                for x in names: c.append(x, x)
                c.set_active(0); c.connect("changed", self.set_group)
                g.attach(c, 1, n, 1, 1)
            else: g.attach(label(name, "aqua-small"), 1, n, 1, 1)
            m = Gtk.ComboBoxText(sensitive=mine, hexpand=True)
            for t, v in self.LEVELS: m.append(str(v), t)
            m.set_active_id(str(st.st_mode >> shift & 6)); m.connect("changed", lambda *a: self.apply())
            self.boxes.append((m, shift)); g.attach(m, 2, n, 1, 1)
        v = vbox(g, spacing=10)
        self.exe = None
        if stat.S_ISREG(st.st_mode):
            self.exe = Gtk.CheckButton(label="Allow running it as a program", active=bool(st.st_mode & 0o100), sensitive=mine)
            self.exe.connect("toggled", lambda *a: self.apply()); v.pack_start(self.exe, False, False, 0)
        elif mine: v.pack_start(hbox(None, button("Apply to Enclosed Items…", self.enclosed)), False, False, 0)
        if not mine: v.pack_start(label("Only the owner can change these privileges.", "aqua-small"), False, False, 0)
        return v

    def _try(self, fn, n):
        try: return fn(n)
        except KeyError: return str(n)

    def bits(self): return {s: int(m.get_active_id() or 0) for m, s in self.boxes}

    def mode_for(self, old, folder, exe=None):
        m = old & ~0o777
        for s, v in self.bits().items():
            m |= v << s
            x = v & 4 if folder else (v & 4 if exe else 0) if exe is not None else (old >> s & 1)
            if x: m |= 1 << s
        return m

    def apply(self):
        p = self.item.path
        try:
            st = os.stat(p)
            os.chmod(p, self.mode_for(stat.S_IMODE(st.st_mode), stat.S_ISDIR(st.st_mode), self.exe.get_active() if self.exe else None))
        except OSError as e: alert(self, "The privileges could not be changed.", e.strerror)

    def set_group(self, c):
        try: os.chown(self.item.path, -1, grp.getgrnam(c.get_active_id()).gr_gid)
        except (OSError, KeyError) as e: alert(self, "The group could not be changed.", str(e))

    def enclosed(self):
        def go(b):
            if b != "Apply": return

            def work(job):
                for root, dirs, files in os.walk(self.item.path, followlinks=False):
                    for n in dirs + files:
                        job.check(); p = os.path.join(root, n); job.current = n
                        try:
                            st = os.lstat(p)
                            if not stat.S_ISLNK(st.st_mode) and st.st_uid == os.getuid(): os.chmod(p, self.mode_for(stat.S_IMODE(st.st_mode), stat.S_ISDIR(st.st_mode)))
                        except OSError: pass
            ops.Job("Changing privileges in “%s”" % self.item.name, "Privileges", work, self)
        alert(self, "Give everything inside “%s” the same privileges?" % self.item.name, "You cannot undo this.", ("Cancel", "Apply"), go)


# --- view options
_options = None


def view_options(win):
    global _options
    if _options: _options.destroy()
    desk = win.is_desktop
    w = _options = Gtk.Window(title="Desktop" if desk else "View Options", type_hint=Gdk.WindowTypeHint.UTILITY, resizable=False)
    win.app.add_window(w); w.set_skip_taskbar_hint(True)
    s = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 32, 128, 16)
    s.set_draw_value(False); s.set_value(win.icon_size()); s.set_size_request(210, -1)
    group = "desktop" if desk else "finder"
    s.connect("value-changed", lambda x: conf.set(group, "icon_size", int(round(x.get_value() / 16) * 16)))
    v = vbox(label("Icon Size:", "aqua-strong"), s, hbox(label("Small", "aqua-small"), None, label("Large", "aqua-small")), spacing=6, margin=16)

    def check(text, g, key):
        c = Gtk.CheckButton(label=text, active=conf.get(g, key)); c.connect("toggled", lambda b: conf.set(g, key, b.get_active())); v.pack_start(c, False, False, 0)
    v.pack_start(Gtk.Separator(), False, False, 6)
    if desk:
        check("Show icons on the desktop", "desktop", "icons"); check("Show disks", "desktop", "show_disks"); check("Show home folder", "desktop", "show_home"); check("Hide .desktop files", "desktop", "hide_desktop_files")
    else:
        v.pack_start(label("Arrange by:", "aqua-strong"), False, False, 0)
        first = None
        for key, text in (("name", "Name"), ("date", "Date Modified"), ("size", "Size"), ("kind", "Kind")):
            r = Gtk.RadioButton.new_with_label_from_widget(first, text); first = first or r
            if win.by == key: r.set_active(True)
            r.connect("toggled", lambda b, k=key: b.get_active() and win.view and (win.sort_by(k, False), conf.set("finder", "sort", k)))
            v.pack_start(r, False, False, 0)
        v.pack_start(Gtk.Separator(), False, False, 6)
    check("Folders before documents", "finder", "folders_first"); check("Show hidden items", "finder", "show_hidden"); check("Open with a single click", "desktop", "single_click")
    w.add(v)

    def gone(*a):
        global _options
        if _options is w: _options = None
    w.connect("destroy", gone); w.connect("key-press-event", lambda x, e: e.keyval == Gdk.KEY_Escape and (x.destroy() or True))
    w.show_all()


# --- servers
def connect_dialog(win):
    old = [x for x in conf.get("finder", "servers", "").split(" ") if x]
    c = Gtk.ComboBoxText.new_with_entry()
    for x in old: c.append_text(x)
    e = c.get_child(); e.set_activates_default(True); e.set_placeholder_text("smb://server/share"); e.set_width_chars(38)
    if old: e.set_text(old[0])

    def go(b):
        a = e.get_text().strip()
        if b != "Connect" or not a: return
        if "://" not in a: a = "smb://" + a.replace("\\", "/").lstrip("/")
        f = Gio.File.new_for_uri(a)
        op = Gtk.MountOperation.new(win)

        def done(f, res):
            try: f.mount_enclosing_volume_finish(res)
            except GLib.Error as err:
                if ops.is_err(err, ops.E.FAILED_HANDLED, ops.E.CANCELLED): return
                if not ops.is_err(err, ops.E.ALREADY_MOUNTED): alert(win.dialog_parent(), "The server “%s” could not be reached." % a, err.message); return
            conf.set("finder", "servers", " ".join([a] + [x for x in old if x != a][:9]))
            win.go(a, win.is_desktop)
        f.mount_enclosing_volume(0, op, None, done)
    alert(win.dialog_parent(), "Connect to Server", "Type an address such as smb://server/share, sftp://user@host, ftp://host, davs://host/path or nfs://host/path.", ("Cancel", "Connect"), go, icon="folder-remote", extra=c)
    e.grab_focus()


def go_to(win):
    e = Gtk.Entry(activates_default=True, width_chars=38)
    comp = Gtk.EntryCompletion(model=Gtk.ListStore(str), text_column=0, inline_completion=True, popup_completion=True, popup_single_match=False)
    e.set_completion(comp)

    def fill(*a):
        t = e.get_text(); d = os.path.dirname(t); full = os.path.expanduser(d) if t.startswith("~") else d
        if d == getattr(fill, "was", None): return
        fill.was = d
        m = comp.get_model(); m.clear()
        try:
            for x in sorted(os.scandir(full or "/"), key=lambda x: x.name.casefold())[:500]:
                if x.is_dir() and not x.name.startswith("."): m.append([os.path.join(d, x.name) + "/"])
        except OSError: pass
    e.connect("changed", fill)
    e.set_text((file_for(win.place()).get_path() or GLib.get_home_dir()).rstrip("/") + "/")

    def go(b):
        t = e.get_text().strip()
        if b != "Go" or not t: return
        f = file_for(t)
        kind = f.query_file_type(0, None)
        if "://" in t or kind == Gio.FileType.DIRECTORY: win.go(f.get_uri(), win.is_desktop)
        elif kind == Gio.FileType.UNKNOWN: alert(win.dialog_parent(), "The folder “%s” cannot be found." % t)
        else: win.app.reveal([f.get_path()])
    alert(win.dialog_parent(), "Go to the folder:", "", ("Cancel", "Go"), go, icon="folder", extra=e)
    e.grab_focus(); e.select_region(0, -1)


# --- renaming many
class RenameMany(Gtk.Dialog):
    def __init__(self, win, items):
        super().__init__(title="Rename Items", transient_for=win.dialog_parent(), modal=True)
        self.win, self.items = win, items
        self.mode = Gtk.ComboBoxText()
        for k, t in (("replace", "Replace Text"), ("add", "Add Text"), ("number", "Name and Number"), ("case", "Change Capitals")): self.mode.append(k, t)
        self.a, self.b, self.n = Gtk.Entry(placeholder_text="Find", width_chars=16), Gtk.Entry(placeholder_text="Replace with", width_chars=16), Gtk.SpinButton.new_with_range(0, 99999, 1)
        self.n.set_value(1)
        self.where = Gtk.ComboBoxText(); self.where.append("after", "after the name"); self.where.append("before", "before the name"); self.where.set_active(0)
        self.how = Gtk.ComboBoxText()
        for k, t in (("lower", "all small"), ("upper", "ALL CAPITALS"), ("title", "First Letters")): self.how.append(k, t)
        self.how.set_active(0)
        self.rx = Gtk.CheckButton(label="Regular expression")
        self.store = Gtk.ListStore(str, str, str)
        t = Gtk.TreeView(model=self.store)
        for n, (title, col) in enumerate((("Name Now", 0), ("New Name", 1))):
            c = Gtk.TreeViewColumn(title, Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE), text=col, foreground=2) if n else Gtk.TreeViewColumn(title, Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE), text=col)
            c.set_expand(True); t.append_column(c)
        sc = scrolled(t, frame=True); sc.set_size_request(500, 230)
        self.note = label("", "aqua-small")
        row = hbox(self.mode, self.a, self.b, self.n, self.where, self.how, self.rx)
        self.get_content_area().pack_start(vbox(row, (sc,), self.note, spacing=10, margin=16), True, True, 0)
        self.add_button("Cancel", Gtk.ResponseType.CANCEL)
        self.ok = self.add_button("Rename", Gtk.ResponseType.OK); self.ok.get_style_context().add_class("default")
        self.set_default_response(Gtk.ResponseType.OK)
        for e in (self.a, self.b, self.n): e.set_activates_default(True)
        self.connect("response", self.done)
        self.get_child().show_all()
        for w, s in ((self.mode, "changed"), (self.a, "changed"), (self.b, "changed"), (self.n, "value-changed"), (self.where, "changed"), (self.how, "changed"), (self.rx, "toggled")): w.connect(s, lambda *x: self.update())
        self.mode.set_active(0)                    # hides what this mode does not need, so the sheet opens at its real size
        self.show()

    def names(self):
        m, a, b = self.mode.get_active_id(), self.a.get_text(), self.b.get_text()
        out = []
        for k, i in enumerate(self.items):
            raw = i.info.get_edit_name()
            base, ext = ops.split_ext(raw, i.is_dir)
            if m == "replace":
                if self.rx.get_active():
                    try: new = re.sub(a, b, base) if a else base
                    except re.error: new = base
                else: new = base.replace(a, b) if a else base
            elif m == "add": new = base + a if self.where.get_active_id() == "after" else a + base
            elif m == "number":
                n = int(self.n.get_value()) + k
                s = str(n).zfill(len(str(int(self.n.get_value()) + len(self.items) - 1)))
                new = (a + " " + s if self.where.get_active_id() == "after" else s + " " + a).strip()
            else: new = getattr(base, self.how.get_active_id())()
            out.append((i, raw, new + ext))
        return out

    def update(self):
        m = self.mode.get_active_id()
        self.b.set_visible(m == "replace"); self.rx.set_visible(m == "replace"); self.a.set_visible(m != "case"); self.n.set_visible(m == "number"); self.where.set_visible(m in ("add", "number")); self.how.set_visible(m == "case")
        self.a.set_placeholder_text({"replace": "Find", "add": "Text", "number": "Name"}.get(m, ""))
        rows = self.names()
        new = {}
        for i, old, n in rows: new.setdefault((i.file.get_parent().get_uri(), n), []).append(i)
        mine = {i.uri for i in self.items}
        bad = 0
        self.store.clear()
        for i, old, n in rows:
            f = i.file.get_parent().get_child(n) if n and "/" not in n and n not in (".", "..") else None
            clash = f is None or len(new[(i.file.get_parent().get_uri(), n)]) > 1 or n != old and f.get_uri() not in mine and ops.exists(f)
            bad += clash
            self.store.append([old, n, "#c02020" if clash else "#000000" if n != old else "#909090"])
        change = sum(1 for _, o, n in rows if o != n)
        self.note.set_text("%s cannot be used, shown in red." % ops.plural(bad, "name") if bad else "%s will be renamed." % ops.plural(change, "item"))
        self.ok.set_sensitive(not bad and change > 0)

    def done(self, d, r):
        rows = [(i.file, o, n) for i, o, n in self.names() if o != n] if r == Gtk.ResponseType.OK else []
        self.destroy()
        if rows: rename_all(rows, self.win)


def rename_all(rows, win):
    """Through temporary names, so that swapping names works."""
    done, tmp = [], []
    try:
        for k, (f, old, new) in enumerate(rows):
            t = f.get_parent().get_child(".cheetah-rename-%d-%d" % (os.getpid(), k)); f.move(t, ops.F.NOFOLLOW_SYMLINKS | ops.F.NO_FALLBACK_FOR_MOVE, None, None, None); tmp.append((t, f, new))
        while tmp:
            t, f, new = tmp[0]
            g = f.get_parent().get_child(new); t.move(g, ops.F.NOFOLLOW_SYMLINKS | ops.F.NO_FALLBACK_FOR_MOVE, None, None, None); tmp.pop(0); done.append((g, new, f.get_basename()))
    except GLib.Error as e:
        for t, f, _ in tmp:                                         # give every one that is left its old name back
            try: t.move(f, ops.F.NOFOLLOW_SYMLINKS, None, None, None)
            except GLib.Error: pass
        alert(win.dialog_parent(), "Not every item could be renamed.", ops.explain(e))
    if done:
        ops.history.push("Rename", lambda: rename_all([(g, n, o) for g, n, o in done], win))
        win.select_later([g.get_uri() for g, _, _ in done])
