"""What windows and the desktop have in common: opening, renaming, the
clipboard, dropping, the Trash, and the menus for them."""
import os
import shlex

from .. import appdb
from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, alert, ask_text, build_menu, fill_menu, spawn
from . import ops
from .model import NOFOLLOW, add_bookmarks, file_for, remove_bookmarks, scheme

COPIED = "x-special/gnome-copied-files"
_cut = set()


def clipboard(): return Gtk.Clipboard.get(Gdk.SELECTION_CLIPBOARD)


def terminal_at(path):
    if not spawn("cheetah-terminal", "--cwd", path): spawn("x-terminal-emulator", cwd=path)


def open_with_menu(items):
    """The programs that can open all of these."""
    apps = None
    for i in items:
        if not i.real or i.app: return None
        mine = Gio.AppInfo.get_recommended_for_type(i.ctype) or Gio.AppInfo.get_all_for_type(i.ctype)
        first = Gio.AppInfo.get_default_for_type(i.ctype, False)
        if first: mine = [first] + [a for a in mine if a.get_id() != first.get_id()]
        ids = [a.get_id() for a in mine]
        apps = mine if apps is None else [a for a in apps if a.get_id() in ids]
    m = Gio.Menu()
    main, rest = Gio.Menu(), Gio.Menu()
    for n, a in enumerate((apps or [])[:14]):
        if not a.get_id(): continue
        it = Gio.MenuItem.new(a.get_name() + (" (default)" if n == 0 else ""), None)
        it.set_action_and_target_value("win.open-with", GLib.Variant("s", a.get_id()))
        if a.get_icon(): it.set_icon(a.get_icon())
        (main if n == 0 else rest).append_item(it)
    for s in (main, rest):
        if s.get_n_items(): m.append_section(None, s)
    m.append_section(None, build_menu([("Other…", "win.open-with-other")]))
    return m


class Finding:
    """Mixed into the browser window and the desktop window. Needs view, place(), app."""
    is_desktop = False

    # --- questions from the views
    def cut_uris(self): return _cut
    def edit_over(self): pass
    def accepts_drops(self): return scheme(self.place()) not in ("computer", "applications")
    def positions_changed(self): pass
    def paint_background(self, cr, w, h):
        from ..ui import dark
        cr.set_source_rgb(*((.118, .122, .129) if dark() else (1, 1, 1))); cr.paint()

    def fs(self):
        i = next(iter(self.folder.items.values()), None) if getattr(self, "folder", None) else None
        return i.fs if i else None

    def dialog_parent(self): return None if self.is_desktop else self
    def items(self): return self.view.selected()
    def uris(self): return [i.uri for i in self.items()]

    # --- opening
    def open_items(self, items, new=False):
        folders = [i for i in items if i.is_dir and not i.app]
        files = [i for i in items if not i.is_dir and not i.app]
        for i in items:
            if i.app: self.start_app(i)
        if len(folders) > 1 or self.is_desktop: new = True
        for i in folders: self.enter(i, new)
        if scheme(self.place()) == "trash" and files:
            alert(self.dialog_parent(), "“%s” cannot be opened because it is in the Trash." % files[0].name, "To use this item, first put it back or drag it out of the Trash."); return
        groups = {}
        for i in files:
            if i.broken: alert(self.dialog_parent(), "The original of “%s” cannot be found." % i.name); continue
            if i.ctype == "application/x-desktop" and i.path: self.open_launcher(i); continue
            if self.runnable(i): self.ask_run(i); continue
            app = Gio.AppInfo.get_default_for_type(i.ctype, False) if i.ctype else None
            if app is None: self.no_app(i); continue
            groups.setdefault(app.get_id(), (app, []))[1].append(i.uri)
        for app, uris in groups.values():
            if not appdb.launch(app, uris=uris): alert(self.dialog_parent(), "“%s” could not be started." % app.get_name())
            else: self.note_recent(uris)

    def note_recent(self, uris):
        for u in uris[:5]: Gtk.RecentManager.get_default().add_item(u)

    def enter(self, i, new=False):
        if i.volume and not i.mount: self.mount(i, new); return
        if i.info and i.info.has_attribute("access::can-read") and not i.info.get_attribute_boolean("access::can-read"):
            alert(self.dialog_parent(), "The folder “%s” could not be opened because you do not have sufficient access privileges." % i.name); return
        self.go(i.target, new)

    def start_app(self, i):
        if not appdb.launch(i.app): alert(self.dialog_parent(), "“%s” could not be started." % i.name)

    def open_launcher(self, i):
        """A .desktop file that is a web link, or a program nobody has vouched for yet."""
        k = GLib.KeyFile()
        try: k.load_from_file(i.path, 0); kind = k.get_string("Desktop Entry", "Type")
        except GLib.Error: kind = ""
        if kind == "Link":
            try: Gio.AppInfo.launch_default_for_uri(k.get_string("Desktop Entry", "URL"), None)
            except GLib.Error as e: alert(self.dialog_parent(), "The link could not be opened.", e.message)
            return
        cmd = k.get_string("Desktop Entry", "Exec") if kind == "Application" and k.has_group("Desktop Entry") and "Exec" in k.get_keys("Desktop Entry")[0] else None

        def go(b):
            if b == "Trust and Open":
                try: os.chmod(i.path, os.stat(i.path).st_mode | 0o100); a = Gio.DesktopAppInfo.new_from_filename(i.path)
                except (OSError, TypeError): return
                appdb.launch(a)
            elif b == "Show Text": self.open_with(appdb.db().get("org.cheetah.TextEdit.desktop"), [i.uri])
        if cmd: alert(self.dialog_parent(), "“%s” starts a program and has not been marked as trusted." % i.name, "It runs this command:\n" + cmd[:300], ("Show Text", "Trust and Open", "Cancel"), go)
        else: self.open_with(appdb.db().get("org.cheetah.TextEdit.desktop"), [i.uri])

    def runnable(self, i):
        return i.path and i.info.get_attribute_uint32("unix::mode") & 0o111 and Gio.content_type_can_be_executable(i.ctype) and (i.ctype in ("application/x-executable", "application/x-pie-executable", "application/vnd.appimage", "application/x-iso9660-appimage")
                                                                                                                                or i.ctype.startswith(("application/x-shellscript", "text/x-", "application/x-perl", "application/x-ruby")))

    def ask_run(self, i):
        binary = not Gio.content_type_is_a(i.ctype, "text/plain")
        b = ("Cancel", "Run in Terminal", "Run") if binary else ("Cancel", "Run in Terminal", "Run", "Open")

        def go(r):
            if r == "Run": spawn(i.path, cwd=os.path.dirname(i.path)) or alert(self.dialog_parent(), "“%s” could not be started." % i.name)
            elif r == "Run in Terminal": spawn("cheetah-terminal", "--cwd", os.path.dirname(i.path), "-e", shlex.quote(i.path))
            elif r == "Open":
                a = Gio.AppInfo.get_default_for_type(i.ctype, False) or appdb.db().get("org.cheetah.TextEdit.desktop")
                a and appdb.launch(a, uris=[i.uri])
        alert(self.dialog_parent(), "“%s” is a program. Do you want to run it?" % i.name, "Only run programs you trust.", b, go, default=b[-1] if not binary else "Cancel")

    def no_app(self, i):
        alert(self.dialog_parent(), "There is no application set to open “%s”." % i.name, "Kind: " + i.kind(), ("Cancel", "Choose Application…"), lambda b: self.choose_app([i]) if b.startswith("Choose") else None)

    def open_with(self, app, uris): appdb.launch(app, uris=uris); self.note_recent(uris)

    def choose_app(self, items):
        d = Gtk.AppChooserDialog(transient_for=self.dialog_parent(), modal=True, content_type=items[0].ctype or "application/octet-stream")
        d.get_widget().set_show_all(True); d.get_widget().set_show_fallback(True)
        d.set_title("Open With")
        always = Gtk.CheckButton(label="Always use it for documents of this kind"); always.set_margin_start(12)
        d.get_content_area().pack_start(always, False, False, 6); always.show()

        def done(dlg, r):
            app = dlg.get_app_info(); on = always.get_active(); dlg.destroy()
            if r != Gtk.ResponseType.OK or not app: return
            if on:
                try: app.set_as_default_for_type(items[0].ctype)
                except GLib.Error as e: alert(self.dialog_parent(), "The default application could not be changed.", e.message)
            self.open_with(app, [i.uri for i in items])
        d.connect("response", done); d.show()

    # --- disks
    def mount(self, i, new=False):
        op = Gtk.MountOperation.new(self)

        def done(v, res):
            try: v.mount_finish(res)
            except GLib.Error as e:
                if not ops.is_err(e, ops.E.FAILED_HANDLED, ops.E.CANCELLED): alert(self.dialog_parent(), "“%s” could not be mounted." % i.name, e.message)
                return
            m = v.get_mount()
            if m: self.go(m.get_default_location().get_uri(), new)
        i.volume.mount(0, op, None, done)

    def act_eject(self):
        for i in self.items(): self.eject(i)

    def eject(self, i): eject(i, self)

    # --- changes
    def rename_item(self, i, text):
        f = ops.rename(i.file, text, self.dialog_parent())
        if f: self.renamed(i.uri, f.get_uri())

    def renamed(self, old, new): self.select_later([new])
    def select_later(self, uris): pass

    def drop(self, uris, item, action, at=None, where=None):
        dest = item.target if item else where or self.place()
        s = scheme(dest)
        web = [u for u in uris if scheme(u) in ("http", "https", "ftp", "mailto")]
        if web and s == "file":
            for u in web: self.save_link(u, dest)
            uris = [u for u in uris if u not in web]
        if not uris: return
        if s == "trash": self.trash(uris); return
        if s == "favorites": add_bookmarks(uris); return
        if s in ("applications", "computer") or item and item.volume and not item.mount: return
        if action == Gdk.DragAction.LINK: ops.link(uris, dest, self.dialog_parent(), self.arrived); return
        apps = [u for u in uris if u.endswith(".desktop") and "/applications/" in u]            # launchers are copied, never moved away
        ops.copy_or_move([u for u in uris if u not in apps], dest, action == Gdk.DragAction.MOVE, self, self.arrived)
        for u in apps: ops.copy_or_move([u], dest, False, self, self.mark_launcher)

    def arrived(self, files):
        self.select_later([f.get_uri() for f in files if f.get_parent()])

    def mark_launcher(self, files):
        for f in files:
            try: os.chmod(f.get_path(), 0o755)
            except OSError: pass
        self.arrived(files)

    def save_link(self, url, dest):
        name = "".join(c for c in url.split("//")[-1].rstrip("/") if c not in "/\\:?*")[:60] or "Link"
        f = ops.free_name(file_for(dest), name + ".desktop")
        k = GLib.KeyFile()
        for a, b in (("Type", "Link"), ("Name", name), ("URL", url), ("Icon", "internet-web-browser")): k.set_string("Desktop Entry", a, b)
        try: k.save_to_file(f.get_path())
        except GLib.Error as e: alert(self.dialog_parent(), "The link could not be saved.", e.message)

    def trash(self, uris):
        mounts = {i.uri: i for i in volumes_by_uri()}
        disks = [mounts[u] for u in uris if u in mounts]
        for i in disks: self.eject(i)                                # dragging a disk to the Trash ejects it
        uris = [u for u in uris if u not in mounts]
        if uris: ops.trash(uris, self.dialog_parent())

    # --- actions on the selection
    def act_open(self): self.open_items(self.items())
    def act_open_new(self): self.open_items(self.items(), True)
    def act_open_with_other(self): self.items() and self.choose_app(self.items())

    def act_trash(self):
        its = [i for i in self.items()]
        if not its: return
        s = scheme(self.place())
        if s == "trash": ops.ask_delete([i.uri for i in its], self); return
        if s == "favorites": remove_bookmarks([i.uri for i in its]); return
        real = [i.uri for i in its if i.real or i.mount]
        if real: self.trash(real)

    def act_delete(self):
        real = [i.uri for i in self.items() if i.real]
        if real: ops.ask_delete(real, self)

    def act_put_back(self): ops.restore(self.items(), self.dialog_parent())

    def act_duplicate(self):
        real = [i.uri for i in self.items() if i.real]
        if real: ops.copy_or_move(real, file_for(real[0]).get_parent().get_uri(), False, self, self.arrived)

    def act_alias(self):
        real = [i for i in self.items() if i.real]
        if real: ops.link([i.uri for i in real], real[0].file.get_parent().get_uri(), self.dialog_parent(), self.arrived)

    def act_original(self):
        for i in self.items()[:1]:
            if not i.link: return
            try: t = os.path.realpath(i.path, strict=True)
            except OSError: alert(self.dialog_parent(), "The original of “%s” cannot be found." % i.name); return
            self.app.reveal([t])

    def act_favorite(self):
        its = [i.target for i in self.items() if i.is_dir and not i.app] or ([self.place()] if scheme(self.place()) in ("file", "smb", "sftp", "ftp", "dav", "davs", "nfs") else [])
        if its: add_bookmarks(its)

    def act_rename(self):
        s = self.items()
        if len(s) == 1: self.view.start_edit(s[0])
        elif s:
            from .info import RenameMany
            RenameMany(self, [i for i in s if i.renamable])

    def act_info(self):
        from .info import show_info, item_for
        its = self.items() or [item_for(self.place())]
        for i in its[:12]:
            if i: show_info(self.app, i)

    def act_new_folder(self):
        if scheme(self.place()) in ("computer", "applications", "favorites", "trash"): return
        f = ops.new_folder(self.place(), self.dialog_parent())
        if f: self.select_later([f.get_uri()], edit=True)

    def act_compress(self):
        paths = [i.path for i in self.items() if i.path and i.real]
        if paths: ops.compress(paths, self)

    def act_compress_options(self):
        """Compress with a choice of name, format, compression and password."""
        from .. import archives
        from ..ui import hbox, label, vbox
        paths = [i.path for i in self.items() if i.path and i.real]
        if not paths: return
        base = ops.split_ext(os.path.basename(paths[0]), os.path.isdir(paths[0]))[0] if len(paths) == 1 else "Archive"
        name = Gtk.Entry(text=base, activates_default=True, width_chars=28)
        fmt = Gtk.ComboBoxText()
        for k, t, _ in archives.FORMATS:
            if archives.available(k): fmt.append(k, t)
        fmt.set_active_id(conf.get("finder", "archive_format") if archives.available(conf.get("finder", "archive_format")) else "zip")
        lvl = Gtk.ComboBoxText()
        for k, t in (("fast", "Faster"), ("normal", "Normal"), ("best", "Smaller")): lvl.append(k, t)
        lvl.set_active_id("normal")
        pw, pw2 = Gtk.Entry(visibility=False, activates_default=True, placeholder_text="None"), Gtk.Entry(visibility=False, activates_default=True)
        hidden = Gtk.CheckButton(label="Include hidden files", active=True)
        note = label("", "aqua-small", wrap=True, max_width_chars=44)
        g = Gtk.Grid(column_spacing=8, row_spacing=6)
        for r, (t, w) in enumerate((("Name:", name), ("Format:", fmt), ("Compression:", lvl), ("Password:", pw), ("Verify:", pw2))):
            g.attach(label(t, x=1), 0, r, 1, 1); g.attach(w, 1, r, 1, 1)
        g.attach(hidden, 1, 5, 1, 1); g.attach(note, 0, 6, 2, 1)

        def fmt_changed(*a):
            k = fmt.get_active_id(); can = archives.takes_password(k)
            for w in (pw, pw2): w.set_sensitive(can)
            note.set_text("Only ZIP and 7-Zip archives can have a password." if not can else "7-Zip also hides the names of the files." if k == "7z" else
                          "With a password, other computers need a program that reads AES-encrypted ZIP files." if archives.seven() else "ZIP's own password protection is weak; choose 7-Zip for real protection.")
        fmt.connect("changed", fmt_changed); fmt_changed()

        def go(b):
            if b != "Compress": return
            k = fmt.get_active_id()
            p = pw.get_text() if archives.takes_password(k) else ""
            if p and p != pw2.get_text(): alert(self.dialog_parent(), "The two passwords are not the same.", "Type the same password twice.", done=lambda b: self.act_compress_options()); return
            conf.set("finder", "archive_format", k)
            ops.compress(paths, self, fmt=k, level=lvl.get_active_id(), password=p or None, hidden=hidden.get_active(), name=name.get_text().strip() or None)
        what = "“%s”" % os.path.basename(paths[0]) if len(paths) == 1 else "%d items" % len(paths)
        alert(self.dialog_parent(), "Compress %s" % what, "", ("Cancel", "Compress"), go, icon="cheetah-expander", extra=g)
        name.grab_focus()

    def act_extract(self):
        paths = [i.path for i in self.items() if i.path and i.ctype in ops.ARCHIVES]
        if paths: spawn("cheetah-expander", *paths)

    def act_extract_to(self):
        from ..ui import file_dialog
        paths = [i.path for i in self.items() if i.path and i.ctype in ops.ARCHIVES]
        if paths: file_dialog(self.dialog_parent(), folders=True, title="Expand To", folder=os.path.dirname(paths[0]), done=lambda d: spawn("cheetah-expander", "--to", d, *paths))

    def act_show_contents(self):
        for i in self.items()[:6]:
            if i.path and i.ctype in ops.ARCHIVES: spawn("cheetah-expander", "--show", i.path)

    def convert_menu(self):
        from .. import pictures
        m = Gio.Menu()
        have = {pictures.kind_for(i.path) for i in self.picture_items()}
        for k, t, ext in pictures.writable():
            if have == {k}: continue                       # already all of this kind
            it = Gio.MenuItem.new("to %s (.%s)" % (t, ext), None); it.set_action_and_target_value("win.convert-image", GLib.Variant("s", k)); m.append_item(it)
        return m

    def picture_items(self):
        from .. import pictures
        kinds = pictures.readable_types()
        return [i for i in self.items() if i.path and i.real and not i.is_dir and i.ctype in kinds and "svg" not in i.ctype]

    def convert_images(self, kind):
        paths = [i.path for i in self.picture_items()]
        if paths: ops.convert_images(paths, kind, self)

    def act_terminal(self):
        s = [i.path for i in self.items() if i.is_dir and i.path]
        p = s[0] if s else file_for(self.place()).get_path()
        terminal_at(p or GLib.get_home_dir())

    def act_copy_path(self):
        clipboard().set_text("\n".join(i.path or i.uri for i in self.items()) or file_for(self.place()).get_path() or self.place(), -1)

    def act_undo(self): ops.history.undo()
    def act_redo(self): ops.history.redo()

    def act_wallpaper(self):
        for i in self.items()[:1]:
            if i.path and i.ctype.startswith("image/"): conf.set("desktop", "wallpaper", i.path)

    # --- clipboard, in the format other file managers use
    def _put(self, cut):
        its = [i for i in self.items() if i.real]
        if not its: return
        uris = [i.uri for i in its]
        _cut.clear()
        if cut: _cut.update(uris)
        targets = [Gtk.TargetEntry.new(COPIED, 0, 0), Gtk.TargetEntry.new("text/uri-list", 0, 1), Gtk.TargetEntry.new("UTF8_STRING", 0, 2), Gtk.TargetEntry.new("text/plain;charset=utf-8", 0, 2)]
        put_clipboard(targets, uris, "\n".join(i.path or i.uri for i in its), cut)
        self.app.redraw()

    def act_cut(self): self._put(True) if not self.text_field("cut-clipboard") else None
    def act_copy(self): self._put(False) if not self.text_field("copy-clipboard") else None

    def text_field(self, signal):
        f = self.get_focus()
        if isinstance(f, Gtk.Entry): f.emit(signal); return True
        return False

    def act_paste(self):
        if self.text_field("paste-clipboard"): return
        s = self.items()
        self.paste_into(self.place())

    def act_paste_into(self):
        for i in self.items()[:1]:
            if i.is_dir: self.paste_into(i.target)

    def paste_into(self, dest):
        if scheme(dest) in ("computer", "applications", "trash"): return

        def got(cb, data):
            raw = data.get_data() if data and data.get_length() > 0 else None
            if raw:
                rows = raw.decode(errors="replace").replace("\r", "").split("\n")
                cut, uris = rows[0] == "cut", [u for u in rows[1:] if u]
            else:
                uris, cut = cb.wait_for_uris() or [], False
            if not uris:
                if cb.wait_is_image_available(): self.paste_image(dest)
                return
            if cut: _cut.clear(); clipboard().clear()
            if scheme(dest) == "favorites": add_bookmarks(uris); return
            ops.copy_or_move(uris, dest, cut, self, self.arrived)
        clipboard().request_contents(Gdk.Atom.intern(COPIED, False), got)

    def paste_image(self, dest):
        pb = clipboard().wait_for_image()
        p = file_for(dest).get_path()
        if not pb or not p: return
        f = ops.free_name(file_for(dest), "Clipping.png")
        try: pb.savev(f.get_path(), "png", [], []); self.arrived([f])
        except GLib.Error as e: alert(self.dialog_parent(), "The picture could not be saved here.", e.message)

    # --- menus
    def context_menu(self, items):
        s, n = scheme(self.place()), len(items)
        if not items: return self.background_menu(s)
        if s == "trash": return [("Put Back", "win.put-back"), None, ("Show Info", "win.info"), None, ("Delete Immediately…", "win.delete")]
        real = all(i.real for i in items)
        spec = [("Open", "win.open")]
        if n == 1 and items[0].is_dir and not items[0].app: spec += [("Open in New Window", "win.open-new")]
        ow = open_with_menu([i for i in items if not i.is_dir]) if real and not any(i.is_dir for i in items) else None
        if ow: spec += [("Open With", ow)]
        spec += [None, ("Show Info", "win.info")]
        if any(i.mount or i.volume for i in items): return spec + ([("Eject", "win.eject")] if any(i.mount for i in items) else [])
        if s == "favorites": return spec + [None, ("Remove from Favorites", "win.trash")]
        if not real: return spec + ([("Show Original", "win.original")] if items[0].link else [])
        spec += [("Rename" if n == 1 else "Rename %d Items…" % n, "win.rename"), ("Duplicate", "win.duplicate"), ("Make Alias", "win.alias")]
        if n == 1 and items[0].link: spec += [("Show Original", "win.original")]
        if all(i.is_dir for i in items): spec += [("Add to Favorites", "win.favorite")]
        spec += [None, ("Cut", "win.cut"), ("Copy", "win.copy")]
        if n == 1 and items[0].is_dir: spec += [("Paste Into Folder", "win.paste-into"), ("Open in Terminal", "win.terminal")]
        spec += [None]
        arch = [i for i in items if i.ctype in ops.ARCHIVES]
        if arch:
            spec += [("Expand", "win.extract"), ("Expand To…", "win.extract-to")]
            if len(arch) == 1: spec += [("Show Contents", "win.show-contents")]
        short = items[0].name if len(items[0].name) <= 28 else items[0].name[:26] + "…"
        spec += [("Compress “%s”" % short.replace("_", "__") if n == 1 else "Compress %d Items" % n, "win.compress"), ("Compress…", "win.compress-options")]
        pics = self.picture_items()
        if pics and len(pics) == n: spec += [("Convert Image" if n == 1 else "Convert %d Pictures" % n, self.convert_menu())]
        if n == 1 and items[0].ctype.startswith("image/"): spec += [("Set as Desktop Picture", "win.wallpaper")]
        return spec + [None, ("Move to Trash", "win.trash")]

    def background_menu(self, s):
        if s == "trash": return [("Empty Trash…", "app.empty-trash"), None, ("Select All", "win.select-all")]
        if s in ("computer", "applications", "favorites"): return [("Show View Options", "win.view-options")] + ([("Connect to Server…", "win.connect")] if s == "computer" else [])
        return [("New Folder", "win.new-folder"), ("New Document", self.templates()), None, ("Paste", "win.paste"), ("Select All", "win.select-all"), None, ("Show Info", "win.info"), ("Open in Terminal", "win.terminal"), None] + self.view_entries()

    def templates(self):
        out = [("Empty Text File", "win.new-file::")]
        d = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_TEMPLATES)
        if d and d != GLib.get_home_dir() and os.path.isdir(d):
            more = [(os.path.splitext(n)[0].replace("_", "__"), "win.new-file::" + os.path.join(d, n)) for n in sorted(os.listdir(d), key=str.casefold) if not n.startswith(".") and os.path.isfile(os.path.join(d, n))]
            if more: out += [None] + more[:30]
        return self._template_menu(out)

    def _template_menu(self, rows):
        m, sec = Gio.Menu(), Gio.Menu()
        for r in rows:
            if r is None: m.append_section(None, sec); sec = Gio.Menu(); continue
            it = Gio.MenuItem.new(r[0], None); it.set_action_and_target_value("win.new-file", GLib.Variant("s", r[1].split("::", 1)[1])); sec.append_item(it)
        m.append_section(None, sec)
        return m

    def make_file(self, template):
        f = ops.new_file(self.place(), template or None, self.dialog_parent())
        if f: self.select_later([f.get_uri()], edit=True)

    def view_entries(self): return [("Show View Options", "win.view-options")]

    def popup(self, items, event):
        m = Gtk.Menu.new_from_model(build_menu(self.context_menu(items)))
        m.attach_to_widget(self, None)
        m.connect("selection-done", lambda *a: GLib.timeout_add(200, lambda: m.destroy() and False))
        if event: m.popup_at_pointer(event)
        else: m.popup_at_widget(self.view, Gdk.Gravity.CENTER, Gdk.Gravity.NORTH_WEST, None)

    def param_actions(self):
        """Actions that carry a value."""
        for name, fn in (("open-with", lambda v: self.open_with(appdb.db().get(v), self.uris())), ("new-file", self.make_file), ("convert-image", self.convert_images)):
            a = Gio.SimpleAction.new(name, GLib.VariantType("s"))
            a.connect("activate", lambda act, v, fn=fn: fn(v.get_string()))
            self.add_action(a)

    def update_actions(self):
        its = self.items()
        s = scheme(self.place())
        real = bool(its) and all(i.real for i in its)
        disk = s not in ("computer", "applications", "favorites", "trash")
        for n, on in (("open", bool(its)), ("open-new", any(i.is_dir for i in its)), ("trash", bool(its) and (real or s == "favorites" or any(i.mount for i in its))), ("delete", real), ("duplicate", real and s != "trash"),
                      ("alias", real and s != "trash"), ("original", len(its) == 1 and its[0].link), ("rename", real and s != "trash" and all(i.renamable for i in its)), ("eject", any(i.mount for i in its)),
                      ("compress", real and s != "trash" and all(i.path for i in its)), ("compress-options", real and s != "trash" and all(i.path for i in its)),
                      ("extract", any(i.ctype in ops.ARCHIVES for i in its)), ("extract-to", any(i.ctype in ops.ARCHIVES for i in its)), ("show-contents", any(i.ctype in ops.ARCHIVES and i.path for i in its)), ("put-back", s == "trash" and bool(its)),
                      ("new-folder", disk), ("paste-into", len(its) == 1 and its[0].is_dir), ("wallpaper", len(its) == 1 and its[0].ctype.startswith("image/")), ("open-with-other", bool(its) and real)):
            self.enable(n, on)
        self.update_undo()

    def update_undo(self):
        self.enable("undo", bool(ops.history.undos)); self.enable("redo", bool(ops.history.redos))


def volumes_by_uri():
    from .model import volumes
    return [i for i in volumes() if i.mount]


def eject(i, win):
    m = i.mount
    if not m: return
    op = Gtk.MountOperation.new(win)

    def done(obj, res):
        try: (obj.eject_with_operation_finish if how == "eject" else obj.unmount_with_operation_finish)(res)
        except GLib.Error as e:
            if not ops.is_err(e, ops.E.FAILED_HANDLED, ops.E.CANCELLED): alert(None, "“%s” could not be ejected." % i.name, "It may be in use. " + e.message)
    how = "eject" if m.can_eject() else "unmount"
    (m.eject_with_operation if how == "eject" else m.unmount_with_operation)(0, op, None, done)


_clip_ref = None


def put_clipboard(targets, uris, text, cut):
    """GTK 3 cannot set custom clipboard data from Python, so a hidden widget owns the selection."""
    global _clip_ref
    if _clip_ref is None:
        _clip_ref = Gtk.Invisible()
        _clip_ref.data = None

        def get(w, sel, info, t):
            uris, text, cut = w.data
            if info == 0: sel.set(sel.get_target(), 8, (("cut" if cut else "copy") + "\n" + "\n".join(uris)).encode())
            elif info == 1: sel.set_uris(uris)
            else: sel.set_text(text, -1)

        def lost(w, e): _cut.clear(); return False
        _clip_ref.connect("selection-get", get); _clip_ref.connect("selection-clear-event", lost)
    a = Gdk.SELECTION_CLIPBOARD
    _clip_ref.data = (uris, text, cut)
    Gtk.selection_clear_targets(_clip_ref, a)
    for t in targets: Gtk.selection_add_target(_clip_ref, a, Gdk.Atom.intern(t.target, False), t.info)
    Gtk.selection_owner_set(_clip_ref, a, Gtk.get_current_event_time())
