"""Expander: unpacks archives next to where they are, and shows what is in them.

cheetah-expander FILE…          expand
cheetah-expander --to DIR FILE…
cheetah-expander --show FILE…   show the contents"""
import os
import shutil
import signal
import subprocess
import tempfile
import threading

from .. import archives
from ..docapp import DocApp, takes_files
from ..ui import HELP, WINDOW, Gdk, Gio, GLib, Gtk, Pango, Window, alert, ask_text, button, file_dialog, hbox, human_size, label, run, scrolled, spawn, themed_icon, vbox

TAR = (".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tbz", ".tbz2", ".tar.xz", ".txz", ".tar.zst", ".tzst", ".tar.lz", ".tar.lzma", ".tar.z")
SINGLE = {".gz": "gzip", ".bz2": "bzip2", ".xz": "xz", ".zst": "zstd", ".lzma": "xz", ".z": "gzip"}
have = shutil.which


class Trouble(Exception): pass
class NeedPassword(Exception): pass


def base_name(path):
    n = os.path.basename(path); low = n.lower()
    for e in sorted(TAR + tuple(SINGLE) + (".zip", ".7z", ".rar", ".deb", ".rpm", ".iso", ".cpio", ".jar", ".cab", ".arj", ".lzh"), key=len, reverse=True):
        if low.endswith(e) and len(n) > len(e): return n[:-len(e)]
    return n + " folder"


def command(path, out, password=None):
    """The program for this kind of archive."""
    low = path.lower()
    seven = have("7z") or have("7zz") or have("7za")
    if low.endswith(TAR): return ["tar", "--no-same-owner", "-xf", path, "-C", out], None
    for e, prog in SINGLE.items():
        if low.endswith(e):
            if not have(prog): raise Trouble("Install “%s” to open this kind of archive." % prog)
            return [prog, "-dc", path], os.path.join(out, base_name(path))
    if low.endswith(".deb"): return ["dpkg-deb", "-R", path, out], None
    if low.endswith((".zip", ".jar", ".cbz", ".epub", ".xpi", ".apk")) and have("unzip") and password is None and not seven: return ["unzip", "-q", "-o", path, "-d", out], None
    if low.endswith((".rar", ".cbr")) and have("unrar"): return ["unrar", "x", "-idq", "-o+", "-p" + (password or "-"), path, out + "/"], None
    if seven: return [seven, "x", "-y", "-bd", "-p" + (password or ""), "-o" + out, path], None
    if low.endswith(".zip"): return ["unzip", "-q", "-o"] + (["-P", password] if password else []) + [path, "-d", out], None
    if have("bsdtar"): return ["bsdtar", "-xf", path, "-C", out], None
    raise Trouble("Install the package “7zip” to open this kind of archive.")


def check_tree(root):
    """Links that point out of the unpacked folder are dropped, so nothing can be written through them later."""
    real = os.path.realpath(root); n = 0
    for d, dirs, files in os.walk(root):
        for x in dirs + files:
            p = os.path.join(d, x)
            if os.path.islink(p):
                t = os.path.realpath(p)
                if t != real and not t.startswith(real + "/"): os.unlink(p); n += 1
    return n


class Task:
    def __init__(self, path, dest, done, password=None):
        self.path, self.dest, self.done, self.password, self.proc, self.stopped, self.out = path, dest, done, password, None, False, None
        threading.Thread(target=self.work, daemon=True).start()

    def stop(self):
        self.stopped = True
        if self.proc and self.proc.poll() is None:
            try: os.killpg(self.proc.pid, signal.SIGTERM)
            except OSError: pass

    def work(self):
        res, err = None, None
        try: res = self.expand()
        except Trouble as e: err = str(e)
        except NeedPassword: err = "password"
        except OSError as e: err = e.strerror or str(e)
        if self.out: shutil.rmtree(self.out, ignore_errors=True)
        GLib.idle_add(self.done, self, res, None if self.stopped else err)

    def expand(self):
        self.out = out = tempfile.mkdtemp(prefix=".expanding-", dir=self.dest)
        argv, single = command(self.path, out, self.password)
        with open(single, "wb") if single else open(os.devnull, "wb") as f:
            self.proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.PIPE, start_new_session=True, env=dict(os.environ, LC_ALL="C.UTF-8"))
            err = self.proc.communicate()[1].decode(errors="replace")
        if self.stopped: return None
        low = err.lower()
        if "password" in low or "encrypted" in low: raise NeedPassword()
        if self.proc.returncode and not (argv[0].endswith("unzip") and self.proc.returncode == 1):
            lines = [l for l in err.strip().splitlines() if l.strip()]
            raise Trouble("\n".join(lines[-3:])[:400] or "The archive is damaged or of an unknown kind.")
        dropped = check_tree(out)
        top = os.listdir(out)
        if not top: raise Trouble("The archive is empty.")
        from ..finder.ops import free_name
        folder = Gio.File.new_for_path(self.dest)
        if len(top) == 1: src, name = os.path.join(out, top[0]), top[0]     # one thing inside: no need for another folder
        else: src, name = out, base_name(self.path)
        final = free_name(folder, name, is_folder=os.path.isdir(src)).get_path()
        if src == out: os.chmod(out, 0o755)
        os.rename(src, final)
        self.dropped = dropped
        return final


class Panel(Window):
    states = {"reveal": True, "trash": False}

    def __init__(self, app):
        super().__init__(app, "Expander", resizable=False)
        self.queue, self.task, self.reveal, self.trash = [], None, True, False
        self.pic = themed_icon("cheetah-expander", 64)
        self.title, self.bar, self.note = label("Drop an archive here to expand it.", ellipsize=3), Gtk.ProgressBar(), label("ZIP, tar, 7z, RAR, gzip and more", "aqua-small", ellipsize=2)
        self.stop = button("Stop", self.halt); self.stop.set_sensitive(False)
        v = vbox(self.title, self.bar, hbox((self.note,), self.stop), spacing=8, valign=Gtk.Align.CENTER); v.set_size_request(330, -1)
        self.box.pack_start(hbox(self.pic, (v,), spacing=16, margin=18), True, True, 0)
        takes_files(self, lambda paths: self.add_dest(paths, None))
        self.connect("destroy", lambda *a: self.halt())
        self.show_all()

    def add_dest(self, paths, dest): self.queue += [(p, dest) for p in paths if os.path.isfile(p)]; self.next()
    def act_reveal(self, on): self.reveal = on
    def act_trash(self, on): self.trash = on

    def next(self, password=None):
        if self.task or not self.queue: return
        path, dest = self.queue[0]
        dest = dest or os.path.dirname(os.path.abspath(path))
        if not os.access(dest, os.W_OK): dest = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DOWNLOAD) or GLib.get_home_dir()
        self.title.set_text("Expanding “%s”" % os.path.basename(path)); self.note.set_text(human_size(os.path.getsize(path)) if os.path.exists(path) else "")
        self.stop.set_sensitive(True)
        self.task = Task(path, dest, self.finished, password)
        self.pulse = GLib.timeout_add(90, self.throb)

    def throb(self):
        if self.task: self.bar.pulse()
        return self.task is not None

    def halt(self):
        self.queue = self.queue[:1]
        if self.task: self.task.stop()

    def finished(self, task, res, err):
        self.task = None
        if not self.get_realized(): return False
        self.stop.set_sensitive(False); self.bar.set_fraction(0)
        path = task.path
        if err == "password":
            self.title.set_text("“%s” needs a password." % os.path.basename(path))

            def again(p): self.next(p) if p else self.skip()
            e = Gtk.Entry(visibility=False, activates_default=True)
            alert(self, "Enter the password for “%s”:" % os.path.basename(path), "That password was not right." if task.password else "", ("Cancel", "Expand"), lambda b: again(e.get_text() if b == "Expand" else None), icon="dialog-password", extra=e); e.grab_focus()
            return False
        self.queue.pop(0)
        if err: self.title.set_text("“%s” was not expanded." % os.path.basename(path)); self.note.set_text(""); alert(self, "“%s” could not be expanded." % os.path.basename(path), err, done=lambda b: self.next()); return False
        if res:
            self.title.set_text("Expanded “%s”" % os.path.basename(path)); self.bar.set_fraction(1)
            self.note.set_text("Saved as “%s”%s" % (os.path.basename(res), " — %d unsafe links left out" % task.dropped if task.dropped else ""))
            if self.trash:
                try: Gio.File.new_for_path(path).trash(None)
                except GLib.Error: pass
            if self.reveal and not self.queue: spawn("cheetah-finder", "--reveal", res)
        else: self.title.set_text("Stopped.")
        if self.queue: self.next()
        elif self.app.once and not err: GLib.timeout_add(1600, lambda: not self.task and self.destroy())
        return False

    def skip(self): self.queue.pop(0); self.title.set_text("Drop an archive here to expand it."); self.note.set_text(""); self.bar.set_fraction(0); self.next()


class Contents(Window):
    """What is in an archive, as a list that opens like folders; take out some or all of it."""

    def __init__(self, app, path):
        super().__init__(app, os.path.basename(path), 640, 460)
        self.path, self.entries, self.password, self.tmp = path, [], None, None
        t = self.add_toolbar()
        t.tool("cheetah-expander", "Expand All", lambda: app.expand([path]))
        self.b_sel = t.tool("folder-download", "Expand Selected", self.act_expand_selected)
        self.b_open = t.tool("document-open", "Open", self.act_open_item)
        t.space(True)
        self.find = Gtk.SearchEntry(placeholder_text="Search", width_chars=18, valign=Gtk.Align.CENTER); self.find.set_margin_end(8)
        self.find.connect("search-changed", lambda e: self.filter.refilter() or self.expand_if_searching())
        t.add_widget(self.find, end=True)
        self.bar = label("Reading “%s”…" % os.path.basename(path), "aqua-small", x=.5, ellipsize=Pango.EllipsizeMode.MIDDLE); self.bar.get_style_context().add_class("finder-status")
        self.box.pack_start(self.bar, False, False, 0)
        self.store = Gtk.TreeStore(Gio.Icon, str, str, str, str, str, bool, float, float)   # icon, name, size, date, kind, path inside, folder, bytes, time
        self.filter = self.store.filter_new(); self.filter.set_visible_func(self.visible)
        self.sorted = Gtk.TreeModelSort(model=self.filter)
        tv = self.tree = Gtk.TreeView(model=self.sorted, enable_search=False, rubber_banding=True)
        tv.get_selection().set_mode(Gtk.SelectionMode.MULTIPLE)
        c = Gtk.TreeViewColumn("Name"); c.set_expand(True); c.set_resizable(True); c.set_sort_column_id(1)
        ic = Gtk.CellRendererPixbuf(stock_size=Gtk.IconSize.MENU); c.pack_start(ic, False); c.add_attribute(ic, "gicon", 0)
        tx = Gtk.CellRendererText(ellipsize=Pango.EllipsizeMode.MIDDLE); c.pack_start(tx, True); c.add_attribute(tx, "text", 1); tv.append_column(c)
        for n, (h, col, sort) in enumerate((("Size", 2, 7), ("Date Modified", 3, 8), ("Kind", 4, 4))):
            cc = Gtk.TreeViewColumn(h, Gtk.CellRendererText(xalign=1 if n == 0 else 0), text=col); cc.set_resizable(True); cc.set_sort_column_id(sort); tv.append_column(cc)
        self.sorted.set_default_sort_func(lambda m, a, b, d: (m[b][6] - m[a][6]) or ((m[a][1].casefold() > m[b][1].casefold()) - (m[a][1].casefold() < m[b][1].casefold())), None)
        tv.connect("row-activated", self.activated)
        tv.get_selection().connect("changed", lambda *a: self.selection_changed())
        tv.connect("button-press-event", self.press)
        tv.drag_source_set(Gdk.ModifierType.BUTTON1_MASK, [Gtk.TargetEntry.new("text/uri-list", 0, 0)], Gdk.DragAction.COPY)
        tv.connect("drag-data-get", self.drag_get)
        self.box.pack_start(scrolled(tv, corner=True), True, True, 0)
        self.connect("destroy", lambda *a: self.tmp and shutil.rmtree(self.tmp, ignore_errors=True))
        self.selection_changed()
        self.show_all()
        self.read()

    def read(self):
        def go():
            try: res, err = archives.list_entries(self.path, self.password), None
            except archives.NeedPassword: res, err = None, "password"
            except (archives.Trouble, OSError, subprocess.SubprocessError) as e: res, err = None, str(e)
            GLib.idle_add(self.got, res, err)
        threading.Thread(target=go, daemon=True).start()

    def got(self, res, err):
        if not self.get_realized(): return False
        if err == "password": self.ask_password(self.read); return False
        if err: self.bar.set_text("This archive could not be read."); alert(self, "“%s” could not be read." % os.path.basename(self.path), err); return False
        self.entries = res
        nodes = {}
        for e in sorted(res, key=lambda e: e.name.count("/")):
            parent = nodes.get(e.name.rpartition("/")[0])
            base = e.name.rpartition("/")[2]
            ctype = "inode/directory" if e.is_dir else Gio.content_type_guess(base, None)[0]
            when = e.mtime.strftime("%d %b %Y, %H:%M") if e.mtime else ""
            nodes[e.name] = self.store.append(parent, [Gio.content_type_get_icon(ctype), base, "" if e.is_dir else human_size(e.size), when, "Folder" if e.is_dir else Gio.content_type_get_description(ctype),
                                                       e.name, e.is_dir, -1 if e.is_dir else e.size, e.mtime.timestamp() if e.mtime else 0])
        n, total, locked = archives.summary(res)
        try: packed = os.path.getsize(self.path)
        except OSError: packed = 0
        saved = " — compressed to %s (%d%%)" % (human_size(packed), round(100 * packed / total)) if total > packed > 0 else ""
        self.bar.set_text("%d file%s, %s%s%s%s" % (n, "" if n == 1 else "s", human_size(total), saved, " — protected by a password" if locked else "", " — only the first %d items are shown" % archives.LIMIT if len(res) >= archives.LIMIT else ""))
        if self.store.iter_n_children(None) == 1: self.tree.expand_row(Gtk.TreePath.new_first(), False)
        return False

    def ask_password(self, then):
        e = Gtk.Entry(visibility=False, activates_default=True)

        def go(b):
            if b == "OK": self.password = e.get_text(); then()
        alert(self, "Enter the password for “%s”:" % os.path.basename(self.path), "That password was not right." if self.password else "", ("Cancel", "OK"), go, icon="dialog-password", extra=e); e.grab_focus()

    def visible(self, m, it, data):
        q = self.find.get_text().strip().casefold()
        if not q: return True
        name = m[it][5].casefold()
        if q in name.rpartition("/")[2]: return True
        return m[it][6] and any(q in e.name.rpartition("/")[2].casefold() for e in self.entries if e.name.casefold().startswith(name + "/"))

    def expand_if_searching(self):
        if self.find.get_text().strip(): self.tree.expand_all()

    def chosen(self):
        m, rows = self.tree.get_selection().get_selected_rows()
        return [m[r][5] for r in rows]

    def selection_changed(self):
        names = self.chosen()
        self.b_sel.set_sensitive(bool(names))
        self.b_open.set_sensitive(len(names) == 1 and not next((e.is_dir for e in self.entries if e.name == names[0]), True))

    def press(self, tv, e):
        if e.button != 3: return False
        r = tv.get_path_at_pos(int(e.x), int(e.y))
        if r and not tv.get_selection().path_is_selected(r[0]): tv.get_selection().unselect_all(); tv.get_selection().select_path(r[0])
        m = Gtk.Menu()
        for t, fn, on in (("Open", self.act_open_item, self.b_open.get_sensitive()), ("Expand Selected To…", self.act_expand_selected, self.b_sel.get_sensitive()), ("Expand All", lambda: self.app.expand([self.path]), True)):
            i = Gtk.MenuItem(label=t); i.set_sensitive(on); i.connect("activate", lambda w, fn=fn: fn()); m.append(i)
        m.show_all(); m.attach_to_widget(tv, None); m.popup_at_pointer(e)
        return True

    def activated(self, tv, path, col):
        m = tv.get_model()
        if m[path][6]: (tv.collapse_row if tv.row_expanded(path) else tv.expand_row)(path, False)
        else: self.act_open_item()

    def take_out(self, names, out, then):
        """Extract in the background; then(error or None)."""
        self.bar.set_text("Taking out %d item%s…" % (len(names), "" if len(names) == 1 else "s"))

        def go():
            try: archives.extract(self.path, names, out, self.password, self.entries); err = None
            except archives.NeedPassword: err = "password"
            except (archives.Trouble, OSError, subprocess.SubprocessError) as e: err = str(e)
            GLib.idle_add(lambda: (done(err), False)[1])

        def done(err):
            if err == "password": self.ask_password(lambda: self.take_out(names, out, then)); return
            self.got_status()
            then(err)
        threading.Thread(target=go, daemon=True).start()

    def got_status(self):
        n, total, locked = archives.summary(self.entries)
        self.bar.set_text("%d file%s, %s" % (n, "" if n == 1 else "s", human_size(total)))

    def scratch(self):
        if not self.tmp: self.tmp = tempfile.mkdtemp(prefix="cheetah-archive-")
        return self.tmp

    def act_open_item(self):
        names = self.chosen()
        if len(names) != 1: return
        out = tempfile.mkdtemp(dir=self.scratch())

        def opened(err):
            if err: alert(self, "“%s” could not be taken out." % names[0].rpartition("/")[2], err); return
            p = os.path.join(out, names[0])
            if os.path.exists(p):
                os.chmod(p, os.stat(p).st_mode & ~0o222)                      # a copy: changes to it would be lost
                try: Gio.AppInfo.launch_default_for_uri(GLib.filename_to_uri(p), None)
                except GLib.Error as e: alert(self, "There is no program to open “%s”." % os.path.basename(p), e.message)
        self.take_out(names, out, opened)

    def act_expand_selected(self):
        names = self.chosen()
        if not names: return

        def to(folder):
            out = tempfile.mkdtemp(prefix=".expanding-", dir=folder)

            def done(err):
                if err: shutil.rmtree(out, ignore_errors=True); alert(self, "The items could not be taken out.", err); return
                from ..finder.ops import free_name
                last = None
                for n in names:
                    src = os.path.join(out, n)
                    if not os.path.lexists(src): continue
                    dst = free_name(Gio.File.new_for_path(folder), os.path.basename(n), is_folder=os.path.isdir(src)).get_path()
                    os.rename(src, dst); last = dst
                shutil.rmtree(out, ignore_errors=True)
                if last: spawn("cheetah-finder", "--reveal", last)
            self.take_out(names, out, done)
        file_dialog(self, folders=True, title="Expand To", folder=os.path.dirname(self.path), done=to)

    def drag_get(self, tv, ctx, data, info, t):
        """Dragged out to the Finder: take the items out to a scratch folder and hand over those."""
        names = self.chosen()
        out = tempfile.mkdtemp(dir=self.scratch())
        try: archives.extract(self.path, names, out, self.password, self.entries)
        except (archives.NeedPassword, archives.Trouble, OSError, subprocess.SubprocessError): return
        data.set_uris([GLib.filename_to_uri(os.path.join(out, n)) for n in names if os.path.lexists(os.path.join(out, n)) and "/" not in n] or
                      [GLib.filename_to_uri(os.path.join(out, n)) for n in names if os.path.lexists(os.path.join(out, n))])


class Expander(DocApp):
    ident, name, icon, blurb = "org.cheetah.Expander", "Expander", "cheetah-expander", "Opens ZIP, tar, 7z and other archives."
    help_topic = "apps"
    filters = (("Archives", ("*.zip", "*.7z", "*.rar", "*.tar", "*.gz", "*.tgz", "*.bz2", "*.xz", "*.zst", "*.deb", "*.iso", "*.cab")),)
    once = False

    def menus(self):
        return [("File", [("Expand…", "app.open", "<Primary>o"), ("Show Contents…", "app.show", "<Primary><Shift>o"), None, ("Close", "win.close", "<Primary>w")]), ("Options", [("Show in Finder When Done", "win.reveal"), ("Move Archives to the Trash When Done", "win.trash")]), WINDOW, HELP]

    def act_show(self):
        file_dialog(self.get_active_window(), filters=[*self.filters, ("All Files", ("*",))], many=True, done=lambda ps: self.open_files(ps, ("--show",)))

    def panel(self): return next((w for w in self.get_windows() if isinstance(w, Panel)), None) or Panel(self)
    def new_window(self): self.panel().present()

    def expand(self, paths): p = self.panel(); p.present(); p.add_dest(paths, None)

    def open_files(self, paths, options=()):
        if "--show" in options:
            for path in paths[:10]:
                w = next((w for w in self.get_windows() if isinstance(w, Contents) and w.path == path), None) or Contents(self, path)
                w.present_with_time(Gtk.get_current_event_time())
            return
        if not self.get_windows(): self.once = True                 # opened by double-clicking: go away afterwards
        dest = None
        if "--to" in options and len(paths) > 1: dest, paths = paths[0], paths[1:]
        p = self.panel(); p.present(); p.add_dest(paths, dest)


def main(): run(Expander())


if __name__ == "__main__": main()
