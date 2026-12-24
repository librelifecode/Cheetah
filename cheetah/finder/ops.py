"""File operations. The work happens in a thread; questions, progress and the
undo list live on the main loop.

Rules that keep files safe: a source is only removed once its own copy is
complete, links are never followed when deleting, deleting stops at the edge of
a disk, and an existing file is only replaced after the person says so. It then goes to
the Trash, where undo finds it."""
import os
import shutil
import threading
import time
from urllib.parse import unquote

from ..config import conf
from ..ui import Gdk, Gio, GLib, Gtk, alert, human_size, label, vbox, hbox, button, themed_icon
from .model import NOFOLLOW, file_for, scheme

F = Gio.FileCopyFlags
E = Gio.IOErrorEnum
Q = "standard::name,standard::type,standard::size,standard::is-symlink,id::filesystem"


class Stop(Exception): pass


def is_err(e, *codes): return any(e.matches(Gio.io_error_quark(), c) for c in codes)
def plural(n, one, many=None): return "%d %s" % (n, one if n == 1 else many or one + "s")
def name_of(f): return GLib.filename_display_name(f.get_basename() or f.get_uri())


def exists(f):
    try: f.query_info("standard::type", NOFOLLOW, None); return True
    except GLib.Error as e: return not is_err(e, E.NOT_FOUND)


def is_dir(f): return f.query_file_type(NOFOLLOW, None) == Gio.FileType.DIRECTORY


def split_ext(name, folder=False):
    if folder: return name, ""
    base, ext = os.path.splitext(name)
    if base.endswith(".tar"): base, ext = base[:-4], ".tar" + ext
    return base, ext


def free_name(folder, name, copy=False, is_folder=False):
    """A name nobody uses yet: "Report copy.txt", "Report copy 2.txt"."""
    base, ext = split_ext(name, is_folder)
    if copy:
        import re
        m = re.match(r"^(.*) copy(?: \d+)?$", base)
        base = (m.group(1) if m else base) + " copy"
    n = 1
    while True:
        f = folder.get_child((base if n == 1 else "%s %d" % (base, n)) + ext)
        if not exists(f): return f
        n += 1


# --- undo
class History:
    def __init__(self): self.undos, self.redos, self.listeners = [], [], []

    def push(self, title, undo, redo=None, keep=False):
        self.undos.append((title, undo, redo))
        del self.undos[:-50]
        if not keep: self.redos.clear()
        self.tell()

    def tell(self):
        for fn in list(self.listeners): fn()

    def undo(self):
        if not self.undos: return
        title, undo, redo = self.undos.pop()
        if redo: self.redos.append((title, undo, redo))
        self.tell(); undo()

    def redo(self):
        if not self.redos: return
        title, undo, redo = self.redos.pop()
        self.undos.append((title, undo, redo))
        self.tell(); redo()


history = History()
running = []


# --- the progress window: one window, a row for each running job
class Progress(Gtk.Window):
    it = None

    @classmethod
    def get(cls):
        if not cls.it: cls.it = cls()
        return cls.it

    def __init__(self):
        super().__init__(title="Copy", resizable=False, type_hint=Gdk.WindowTypeHint.DIALOG)
        self.set_position(Gtk.WindowPosition.CENTER)
        self.box = vbox(spacing=0)
        self.box.set_size_request(430, -1)
        self.add(self.box)
        self.set_focus_on_map(False)
        self.connect("delete-event", lambda *a: self.hide() or True)

    def row(self, job):
        r = hbox(spacing=14, margin=14)
        r.icon = themed_icon("edit-delete-aqua" if job.verb == "Deleting" else "folder", 40); r.icon.set_valign(Gtk.Align.START)
        r.title, r.bar, r.detail = label(job.title, ellipsize=3), Gtk.ProgressBar(), label("Preparing…", "aqua-small", ellipsize=2)
        r.pack_start(r.icon, False, False, 0)
        r.pack_start(vbox(r.title, r.bar, r.detail, spacing=5), True, True, 0)
        stop = button("Stop", job.stop); stop.set_valign(Gtk.Align.CENTER)
        r.pack_start(stop, False, False, 0)
        self.box.pack_start(r, False, False, 0)
        self.set_title(job.verb)
        self.show_all()
        return r

    def drop(self, r):
        self.box.remove(r)
        if not self.box.get_children(): self.hide()
        else: self.resize(1, 1)


class Job:
    """One operation. Subclass-free: pass the function that does the work."""

    def __init__(self, title, verb, work, parent=None, done=None):
        self.title, self.verb, self.work, self.parent, self.done = title, verb, work, parent, done
        self.cancel, self.total, self.count, self.bytes, self.items = Gio.Cancellable(), 0, 0, 0, 0
        self.current, self.policy, self.errors, self.row = "", None, [], None
        self.arrived, self.log, self.emptied = [], [], []            # what is new, how to undo it, and folders that were merged away
        self.started, self.asking = time.monotonic(), False
        running.append(self)
        self.tick = GLib.timeout_add(120, self.show)
        threading.Thread(target=self.run, daemon=True).start()

    # --- in the thread
    def run(self):
        err = None
        try: self.work(self)
        except Stop: err = "stopped"
        except GLib.Error as e: err = "stopped" if is_err(e, E.CANCELLED) else e
        except OSError as e: err = GLib.Error.new_literal(Gio.io_error_quark(), "%s: %s" % (e.strerror, e.filename or ""), E.FAILED)
        except Exception as e:                                      # noqa: BLE001 - a crash here must still be reported
            import traceback; traceback.print_exc()
            err = GLib.Error.new_literal(Gio.io_error_quark(), "Unexpected problem: %s" % e, E.FAILED)
        GLib.idle_add(self.finish, err)

    def check(self):
        if self.cancel.is_cancelled(): raise Stop()

    def ask(self, fn):
        """Run fn(answer) on the main loop and wait here for the answer."""
        ev, box = threading.Event(), []

        def answer(v): box.append(v); ev.set()
        t, self.asking = time.monotonic(), True
        GLib.idle_add(lambda: fn(answer) and False)
        ev.wait()
        self.asking = False; self.started += time.monotonic() - t          # thinking is not working time
        return box[0]

    def came(self, src, dst, mark=None):
        """src is now at dst. mark tells which item in the Trash was there before."""
        self.arrived.append(dst); self.log.append((src, dst, mark))

    def problem(self, text, detail, many):
        """Something went wrong with one item: skip it or stop."""
        if self.policy and "skip-errors" in self.policy: self.errors.append(text); return
        b = ("Stop", "Skip All", "Skip") if many else ("Stop", "Skip")
        r = self.ask(lambda ans: alert(self.window(), text, detail, b, ans, icon="dialog-warning-aqua"))
        if r in ("Stop", None): raise Stop()
        if r == "Skip All": self.policy = (self.policy or "") + " skip-errors"
        self.errors.append(text)

    # --- on the main loop
    def window(self): return self.parent if self.parent and self.parent.get_visible() and not getattr(self.parent, "is_desktop", False) else None
    def stop(self): self.cancel.cancel()

    def show(self):
        if self.asking or not self.row and time.monotonic() - self.started < .8: return True
        if not self.row: self.row = Progress.get().row(self)
        r = self.row
        if self.total:
            frac = min(1, self.bytes / self.total) if self.total > 0 else 0
            r.bar.set_fraction(frac)
            t = time.monotonic() - self.started
            left = t / frac - t if frac > .02 and t > 3 else None
            eta = "" if left is None else " — about %s left" % (plural(int(left // 60) + 1, "minute") if left > 55 else plural(max(5, int(left // 5 + 1) * 5), "second"))
            r.detail.set_text("%s of %s%s" % (human_size(self.bytes), human_size(self.total), eta))
        elif self.items: r.bar.set_fraction(min(1, self.count / self.items)); r.detail.set_text(self.current)
        else: r.bar.pulse(); r.detail.set_text(self.current or "Preparing…")
        return True

    def finish(self, err):
        GLib.source_remove(self.tick)
        running.remove(self)
        if self.row: Progress.get().drop(self.row)
        if err and err != "stopped":
            alert(self.window(), "The operation could not be completed.", err.message, icon="dialog-warning-aqua")
        if self.done: self.done(self)
        return False


# --- copying and moving
def measure(job, files):
    total = 0
    for f in files:
        stack = [f]
        while stack:
            job.check()
            x = stack.pop()
            try: i = x.query_info(Q, NOFOLLOW, job.cancel)
            except GLib.Error as e:
                if is_err(e, E.CANCELLED): raise
                continue
            job.items += 1
            if i.get_file_type() == Gio.FileType.DIRECTORY:
                try:
                    for c in x.enumerate_children(Q, NOFOLLOW, job.cancel): stack.append(x.get_child(c.get_name()))
                except GLib.Error as e:
                    if is_err(e, E.CANCELLED): raise
            else: total += i.get_size()
    return total


def check_space(job, dest, need):
    try: i = dest.query_filesystem_info("filesystem::free", job.cancel)
    except GLib.Error: return
    if i.has_attribute("filesystem::free") and need > i.get_attribute_uint64("filesystem::free"):
        raise GLib.Error.new_literal(Gio.io_error_quark(), "There is not enough room: %s are needed and %s are free." % (human_size(need), human_size(i.get_attribute_uint64("filesystem::free"))), E.NO_SPACE)


def conflict(job, src, dst, many):
    """What to do about a name that is taken: replace, keep, skip or merge."""
    if job.policy:
        for p in ("replace-all", "keep-all", "skip-all"):
            if p in job.policy: return p[:-4]
    folders = is_dir(src) and is_dir(dst)

    def when(f):
        try:
            i = f.query_info("time::modified,standard::size", NOFOLLOW, None)
            from .model import date_text
            return date_text(i.get_attribute_uint64("time::modified")) + ("" if is_dir(f) else ", " + human_size(i.get_size()))
        except GLib.Error: return "unknown"
    detail = "New: %s\nExisting: %s" % (when(src), when(dst))
    if folders: detail = "Merging adds the new items to the folder that is already there.\n\n" + detail
    else: detail += "\n\n" + ("Replace puts the existing one in the Trash." if can_trash(dst) else "There is no Trash here, so Replace deletes the existing one for good.")
    doit = "Merge" if folders else "Replace"

    def show(ans):
        every = Gtk.CheckButton(label="Do this for every item that is already there")
        alert(job.window(), "An item named “%s” already exists in this location." % name_of(dst), detail, ("Stop", "Skip", "Keep Both", doit),
              lambda b: ans((b, every.get_active())), default="Keep Both", extra=every if many else None)
    b, every = job.ask(show)
    if b in ("Stop", None): raise Stop()
    word = {"Skip": "skip", "Keep Both": "keep"}.get(b, "replace")
    if every: job.policy = (job.policy or "") + " %s-all" % word
    return word


def transfer(job, src, dst, move, many, top=True):
    """Copy or move one item. True if everything in it arrived. top: undoing the job has to know about it by itself."""
    job.check()
    job.current = name_of(src)
    merge = False
    if exists(dst):
        what = conflict(job, src, dst, many)
        if what == "skip": return False
        if what == "keep": dst = free_name(dst.get_parent(), name_of(dst), is_folder=is_dir(src))
        elif is_dir(src) and is_dir(dst): merge = True
        else: return replace(job, src, dst, move, many)
    folder = is_dir(src)
    if move and not merge:
        try:
            src.move(dst, F.NOFOLLOW_SYMLINKS | F.NO_FALLBACK_FOR_MOVE, job.cancel, None, None)
            if top: job.came(src, dst)
            job.count += 1
            return True
        except GLib.Error as e:
            if not is_err(e, E.NOT_SUPPORTED, E.WOULD_RECURSE, E.WOULD_MERGE): return failed(job, src, dst, e, many)
    if not folder:
        base = job.bytes
        try: src.copy(dst, F.NOFOLLOW_SYMLINKS, job.cancel, lambda n, t, *a: setattr(job, "bytes", base + n), None)
        except GLib.Error as e:
            if not is_err(e, E.EXISTS):                              # never leave half a file behind
                try: dst.delete(None)
                except GLib.Error: pass
            return failed(job, src, dst, e, many)
        job.count += 1
        if move:
            try: src.delete(job.cancel)
            except GLib.Error as e: return failed(job, src, dst, e, many)
        if top: job.came(src, dst)
        return True
    try:
        if not merge: dst.make_directory(job.cancel)
        kids = [i.get_name() for i in src.enumerate_children("standard::name", NOFOLLOW, job.cancel)]
    except GLib.Error as e: return failed(job, src, dst, e, many)
    if top: job.arrived.append(dst) if merge else job.came(src, dst)
    ok = True
    for n in kids: ok = transfer(job, src.get_child(n), dst.get_child(n), move, True, merge and top) and ok
    if not merge:
        try: src.copy_attributes(dst, F.NOFOLLOW_SYMLINKS, job.cancel)
        except GLib.Error: pass
    if move and ok:
        try: src.delete(job.cancel)                                  # only works once it is empty
        except GLib.Error as e: return failed(job, src, dst, e, many)
        if merge: job.emptied.append(src)
    return ok


def ident(f):
    """What stays the same about a file when it moves within its disk."""
    try: s = os.lstat(f.get_path())
    except (OSError, TypeError): return None
    return s.st_dev, s.st_ino


def replace(job, src, dst, move, many):
    """Put src where dst is. The new one arrives under a name of its own first and the old one then goes
    to the Trash, so that both are safe whatever happens. Without a Trash the old one is overwritten."""
    if not (can_trash(dst) and ident(dst)) and not is_dir(src) and not is_dir(dst): return overwrite(job, src, dst, move, many)
    new, mark = free_name(dst.get_parent(), name_of(dst), is_folder=is_dir(src)), ident(dst)
    ok = transfer(job, src, new, move, many, False)
    if not ok and not is_dir(new): return False                      # for a folder, the person chose to go on without some of it
    try:
        dst.trash(job.cancel)
        try: new.move(dst, F.NOFOLLOW_SYMLINKS | F.NO_FALLBACK_FOR_MOVE, None, None, None)
        except GLib.Error:
            old = in_trash(dst, mark)
            if old: bring_back(job, old, dst)
            raise
    except GLib.Error as e:
        if is_err(e, E.NOT_SUPPORTED) and not is_dir(new) and not is_dir(dst) and exists(dst):        # no Trash here after all
            try: new.move(dst, F.NOFOLLOW_SYMLINKS | F.OVERWRITE, None, None, None); job.arrived.append(dst); return True
            except GLib.Error as x: e = x
        try: new.move(src, F.NOFOLLOW_SYMLINKS, None, None, None) if move else remove_tree(job, new)
        except GLib.Error: pass
        return failed(job, src, dst, e, many)
    job.came(src, dst, mark)
    return ok


def can_trash(f):
    try: return f.query_info("access::can-trash", NOFOLLOW, None).get_attribute_boolean("access::can-trash")
    except GLib.Error: return False


def overwrite(job, src, dst, move, many):
    base = job.bytes
    try:
        if move:
            try: src.move(dst, F.NOFOLLOW_SYMLINKS | F.NO_FALLBACK_FOR_MOVE | F.OVERWRITE, job.cancel, None, None); job.arrived.append(dst); return True
            except GLib.Error as e:
                if not is_err(e, E.NOT_SUPPORTED, E.WOULD_RECURSE, E.WOULD_MERGE): raise
        src.copy(dst, F.NOFOLLOW_SYMLINKS | F.OVERWRITE, job.cancel, lambda n, t, *a: setattr(job, "bytes", base + n), None)
        if move: src.delete(job.cancel)
    except GLib.Error as e: return failed(job, src, dst, e, many)
    finally: job.count += 1
    job.arrived.append(dst)
    return True


def failed(job, src, dst, e, many):
    if is_err(e, E.CANCELLED): raise Stop()
    job.problem("“%s” could not be %s." % (name_of(src), "moved" if job.verb == "Moving" else "copied"), explain(e), many)
    return False


def explain(e):
    if is_err(e, E.PERMISSION_DENIED): return "You do not have permission to change this location."
    if is_err(e, E.READ_ONLY): return "The disk is read-only."
    if is_err(e, E.NO_SPACE): return "The disk is full."
    return e.message


def within(f, folder): return f.equal(folder) or f.has_prefix(folder)


def copy_or_move(uris, dest_uri, move=False, parent=None, done=None, record=True):
    dest = file_for(dest_uri)
    srcs = [Gio.File.new_for_uri(u) for u in uris]
    bad = next((s for s in srcs if within(dest, s) and not (not move and s.get_parent() and s.get_parent().equal(dest))), None)
    if bad:
        alert(parent if not getattr(parent, "is_desktop", False) else None, "“%s” cannot be put inside itself." % name_of(bad)); return
    if move: srcs = [s for s in srcs if not (s.get_parent() and s.get_parent().equal(dest))]
    if not srcs: return

    def work(job):
        local = [s for s in srcs]
        try: fs = dest.query_info("id::filesystem", 0, job.cancel).get_attribute_string("id::filesystem")
        except GLib.Error: fs = None

        def crosses(s):
            try: return s.query_info("id::filesystem", NOFOLLOW, job.cancel).get_attribute_string("id::filesystem") != fs or fs is None
            except GLib.Error: return True
        heavy = local if not move else [s for s in local if crosses(s)]
        need = measure(job, heavy)
        if need: check_space(job, dest, need)
        job.total = need
        for s in local:
            name = s.get_basename()
            if scheme(s.get_uri()) not in ("file",):                 # trash and network names can be escaped
                try: name = s.query_info("standard::display-name", 0, None).get_display_name()
                except GLib.Error: pass
            same = s.get_parent() and s.get_parent().equal(dest)
            d = free_name(dest, name, copy=True, is_folder=is_dir(s)) if same else dest.get_child(name)
            transfer(job, s, d, move, len(local) > 1)

    def finished(job):
        if record and job.log:
            word = plural(len(job.log), "Item") if len(job.log) > 1 else "“%s”" % name_of(job.log[0][0])
            title = ("Move of " if move else "Copy of ") + word
            if any(mark or not b.get_parent().equal(dest) for _, b, mark in job.log):       # something was replaced or merged
                was = dict(log=job.log, emptied=job.emptied)
                history.push(title, lambda: take_back(was, move, parent), lambda: again(was, move, parent))
            else:
                pairs = [(a, b) for a, b, _ in job.log]
                if move: history.push(title, lambda: move_back(pairs, parent), lambda: copy_or_move([a.get_uri() for a, _ in pairs], dest_uri, True, parent, record=False))
                else: history.push(title, lambda: trash([b.get_uri() for _, b in pairs], parent, record=False), lambda: copy_or_move(uris, dest_uri, False, parent, record=False))
        if done: done([b for b in job.arrived if b.get_parent().equal(dest)])
    n = len(srcs)
    what = plural(n, "item") if n > 1 else "“%s”" % name_of(srcs[0])
    return Job("%s %s to “%s”" % ("Moving" if move else "Copying", what, name_of(dest) if dest.get_uri() != "file:///" else "/"), "Moving" if move else "Copying", work, parent, finished)


def move_back(pairs, parent):
    def work(job):
        for a, b in pairs:
            if exists(b): transfer(job, b, a, True, len(pairs) > 1)
    return Job("Putting back " + plural(len(pairs), "item"), "Moving", work, parent)


def link(uris, dest_uri, parent=None, done=None):
    dest, made = file_for(dest_uri), []
    for u in uris:
        s = Gio.File.new_for_uri(u)
        if not s.get_path(): continue
        base, ext = split_ext(name_of(s), is_dir(s))
        d = dest.get_child(s.get_basename())
        if exists(d): d = free_name(dest, base + " alias" + ext, is_folder=is_dir(s))
        try: d.make_symbolic_link(s.get_path(), None); made.append(d)
        except GLib.Error as e: alert(parent, "The alias could not be made.", explain(e)); break
    if made: history.push("Make Alias", lambda: trash([m.get_uri() for m in made], parent, record=False), lambda: link(uris, dest_uri, parent))
    if done: done(made)


def take_back(was, moved, parent):
    """Undo of a job that replaced or merged something: the new items leave, and the old ones come back out of the Trash."""
    def work(job):
        for f in reversed(was["emptied"]):
            if not exists(f): f.make_directory_with_parents(job.cancel)
        for a, b, mark in reversed(was["log"]):
            job.check(); old = None
            if mark:
                old = in_trash(b, mark)
                if not old: job.problem("The “%s” that was replaced is no longer in the Trash." % name_of(b), "The new one was left where it is.", len(was["log"]) > 1); continue
            if exists(b):
                if moved:
                    if not _return(job, b, a, True): continue
                else:
                    try: b.trash(job.cancel)
                    except GLib.Error as e: job.problem("“%s” could not be moved to the Trash." % name_of(b), explain(e), len(was["log"]) > 1); continue
            if old: bring_back(job, old, b)
    return Job("Undoing the " + ("move" if moved else "copy"), "Moving", work, parent)


def again(was, moved, parent):
    """Redo of the same."""
    def work(job):
        job.policy = "replace-all"
        for a, b, _ in was["log"]: transfer(job, a, b, moved, len(was["log"]) > 1)
        for f in was["emptied"]:
            try: f.delete(job.cancel)
            except GLib.Error: pass                                  # something else is in it by now

    def finished(job): was["log"] = job.log                          # the Trash holds other copies now
    return Job("Moving again" if moved else "Copying again", "Moving" if moved else "Copying", work, parent, finished)


# --- trash and delete
def trash(uris, parent=None, done=None, record=True):
    files = [Gio.File.new_for_uri(u) for u in uris]
    home = Gio.File.new_for_path(GLib.get_home_dir())
    keep = next((f for f in files if within(home, f)), None)
    if keep: alert(parent, "“%s” cannot be moved to the Trash." % name_of(keep), "It contains your home folder."); return
    gone, stuck = [], []

    def work(job):
        job.items = len(files)
        for f in files:
            job.check(); job.current = name_of(f)
            try: f.trash(job.cancel); gone.append(f.get_uri())
            except GLib.Error as e:
                if is_err(e, E.NOT_SUPPORTED): stuck.append(f)
                else: job.problem("“%s” could not be moved to the Trash." % name_of(f), explain(e), len(files) > 1)
            job.count += 1

    def finished(job):
        if gone and record: history.push("Move to Trash", lambda: put_back_paths(gone, parent), lambda: trash(gone, parent, record=False))
        if stuck:
            what = "“%s”" % name_of(stuck[0]) if len(stuck) == 1 else "%d items" % len(stuck)
            alert(parent, "%s cannot be moved to the Trash. Delete immediately?" % what, "This disk has no Trash. You cannot undo this.", ("Delete", "Cancel"),
                  lambda b: delete([f.get_uri() for f in stuck], parent) if b == "Delete" else None)
        if done: done(gone)
    return Job("Moving %s to the Trash" % plural(len(files), "item"), "Trash", work, parent, finished)


def remove_tree(job, f, fs=None, top=True):
    """Delete f and everything in it, without following links or crossing onto another disk."""
    job.check()
    job.current = name_of(f)
    i = f.query_info(Q, NOFOLLOW, job.cancel)
    here = i.get_attribute_string("id::filesystem")
    if i.get_file_type() == Gio.FileType.DIRECTORY and scheme(f.get_uri()) != "trash":
        if fs and here != fs: raise GLib.Error.new_literal(Gio.io_error_quark(), "“%s” is another disk, so it was left alone." % name_of(f), E.BUSY)
        for c in list(f.enumerate_children("standard::name", NOFOLLOW, job.cancel)): remove_tree(job, f.get_child(c.get_name()), here, False)
    f.delete(job.cancel)
    job.count += 1


def delete(uris, parent=None, done=None):
    """Delete for good. Callers have already asked."""
    files = [Gio.File.new_for_uri(u) for u in uris]
    home = Gio.File.new_for_path(GLib.get_home_dir())
    keep = next((f for f in files if scheme(f.get_uri()) == "file" and within(home, f)), None)
    if keep: alert(parent, "“%s” cannot be deleted." % name_of(keep), "It contains your home folder."); return

    def work(job):
        for f in files:
            try: remove_tree(job, f)
            except GLib.Error as e:
                if is_err(e, E.CANCELLED): raise Stop()
                job.problem("“%s” could not be deleted completely." % name_of(f), explain(e), len(files) > 1)
    return Job("Deleting " + plural(len(files), "item"), "Deleting", work, parent, lambda job: done and done())


def ask_delete(uris, parent, done=None):
    if not conf.get("finder", "confirm_delete"): return delete(uris, parent, done)
    what = "“%s”" % name_of(Gio.File.new_for_uri(uris[0])) if len(uris) == 1 else "these %d items" % len(uris)
    alert(None if getattr(parent, "is_desktop", False) else parent, "Are you sure you want to delete %s?" % what, "Deleted items do not go to the Trash. You cannot undo this action.", ("Delete", "Cancel"),
          lambda b: delete(uris, parent, done) if b == "Delete" else None)


def trash_entries():
    """[(trash file, original path, deletion date)]"""
    out = []
    t = Gio.File.new_for_uri("trash:///")
    try:
        for i in t.enumerate_children("standard::name,trash::orig-path,trash::deletion-date", 0, None):
            out.append((t.get_child(i.get_name()), i.get_attribute_byte_string("trash::orig-path"), i.get_attribute_string("trash::deletion-date") or ""))
    except GLib.Error: pass
    return out


def trash_folders(f):
    """Where the Trash of the disk f is on may keep its things: in the home folder or at the top of the disk."""
    out, top = [os.path.join(GLib.get_user_data_dir(), "Trash")], os.path.realpath(os.path.dirname(f.get_path()))
    while not os.path.ismount(top): top = os.path.dirname(top)
    return out + [os.path.join(top, ".Trash", str(os.getuid())), os.path.join(top, ".Trash-%d" % os.getuid())]


def in_trash(f, mark):
    """(the item in the Trash that used to be f, told from others of that name by its mark, and the note beside it).
    This looks at the disk, as trash:/// can take a while to list something new."""
    for d in trash_folders(f):
        try: names = [e.name for e in os.scandir(os.path.join(d, "files")) if e.inode() == mark[1]]
        except OSError: continue
        for n in names:
            t, note, k = Gio.File.new_for_path(os.path.join(d, "files", n)), os.path.join(d, "info", n + ".trashinfo"), GLib.KeyFile()
            try: k.load_from_file(note, GLib.KeyFileFlags.NONE); was = unquote(k.get_value("Trash Info", "Path"))
            except GLib.Error: continue
            if ident(t) == mark and os.path.basename(was) == f.get_basename(): return t, note
    return None


def bring_back(job, found, f):
    if not transfer(job, found[0], f, True, True): return False
    try: os.unlink(found[1])
    except OSError: pass
    return True


def put_back_paths(uris, parent):
    """Undo of a move to the Trash. The Trash can take a moment to list something new."""
    want = {Gio.File.new_for_uri(u).get_path() for u in uris}

    def work(job):
        best, end = {}, time.monotonic() + 4
        while True:
            for f, orig, when in trash_entries():
                if orig in want and (orig not in best or when > best[orig][1]): best[orig] = (f, when)
            if len(best) == len(want) or time.monotonic() > end: break
            job.check(); time.sleep(.15)
        for orig, (f, _) in best.items(): _return(job, f, Gio.File.new_for_path(orig), len(want) > 1)
        if len(best) < len(want): job.problem("Some items are no longer in the Trash.", "\n".join(sorted(want - set(best))[:5]), False)
    return Job("Putting back " + plural(len(want), "item"), "Moving", work, parent)


def _return(job, a, b, many):
    p = b.get_parent()
    if p and not exists(p): p.make_directory_with_parents(job.cancel)
    return transfer(job, a, b, True, many)


def put_back(pairs, parent, done=None):
    def work(job):
        for a, b in pairs: _return(job, a, b, len(pairs) > 1)
    return Job("Putting back " + plural(len(pairs), "item"), "Moving", work, parent, lambda j: done and done())


def restore(items, parent):
    pairs = []
    for i in items:
        o = i.info.get_attribute_byte_string("trash::orig-path") if i.info else None
        if o: pairs.append((i.file, Gio.File.new_for_path(o)))
    if pairs: put_back(pairs, parent)


def empty_trash(parent=None, ask=True, done=None):
    items = [f for f, _, _ in trash_entries()]
    if not items:
        if done: done()
        return

    def go(b="Empty"):
        if b != "Empty Trash" and b != "Empty": return done and done()

        def work(job):
            job.items = len(items)
            for f in items:
                job.check(); job.current = name_of(f)
                try: f.delete(job.cancel)
                except GLib.Error as e:
                    if is_err(e, E.CANCELLED): raise Stop()
                    job.problem("“%s” could not be deleted." % name_of(f), explain(e), len(items) > 1)
                job.count += 1
        Job("Emptying the Trash", "Deleting", work, parent, lambda j: done and done())
    if ask and conf.get("finder", "confirm_trash"):
        alert(None if getattr(parent, "is_desktop", False) else parent, "Are you sure you want to remove the items in the Trash permanently?", "%s will be deleted. You cannot undo this action." % plural(len(items), "item"),
              ("Cancel", "Empty Trash"), go, icon="user-trash-full", default="Cancel")
    else: go()


# --- small changes, done at once
def new_folder(where, parent=None, name="untitled folder"):
    f = free_name(file_for(where), name, is_folder=True)
    try: f.make_directory(None)
    except GLib.Error as e: alert(parent, "A folder could not be made here.", explain(e)); return None

    def undo():
        try: f.delete(None)                                          # refuses if something was put inside
        except GLib.Error as e: alert(None, "“%s” could not be removed." % name_of(f), explain(e))
    history.push("New Folder", undo, lambda: new_folder(where, parent, name) and None)
    return f


def new_file(where, template=None, parent=None):
    d = file_for(where)
    try:
        if template:
            f = free_name(d, os.path.basename(template)); Gio.File.new_for_path(template).copy(f, F.TARGET_DEFAULT_PERMS, None, None, None)
        else: f = free_name(d, "untitled.txt"); f.create(0, None).close(None)
    except GLib.Error as e: alert(parent, "The document could not be made here.", explain(e)); return None
    history.push("New Document", lambda: trash([f.get_uri()], parent, record=False))
    return f


def rename(f, new, parent=None, record=True):
    """Returns the renamed file, or None."""
    old = name_of(f)
    if new == old or not new: return None
    if "/" in new or new in (".", ".."): alert(parent, "The name “%s” cannot be used." % new, "Names cannot contain a slash."); return None
    p = f.get_parent()
    if p and exists(p.get_child(new)):
        alert(parent, "The name “%s” is already taken." % new, "Please choose a different name."); return None
    try: r = f.set_display_name(new, None)
    except GLib.Error as e: alert(parent, "“%s” could not be renamed." % old, explain(e)); return None
    if record: history.push("Rename", lambda: rename(r, old, parent, False), lambda: rename(f, new, parent, False))
    return r


# --- archives
ARCHIVES = {"application/zip", "application/x-tar", "application/x-compressed-tar", "application/gzip", "application/x-gzip", "application/x-bzip2", "application/x-bzip", "application/x-bzip-compressed-tar",
            "application/x-bzip2-compressed-tar", "application/x-xz", "application/x-xz-compressed-tar", "application/zstd", "application/x-zstd-compressed-tar", "application/x-7z-compressed", "application/vnd.rar",
            "application/x-rar", "application/x-cpio", "application/vnd.debian.binary-package", "application/x-deb", "application/x-iso9660-image", "application/x-java-archive", "application/x-lzma-compressed-tar"}


def compress(paths, parent=None, fmt=None, level="normal", password=None, hidden=True, name=None, folder=None):
    """Make an archive beside the first item, called after it (or name)."""
    from .. import archives
    folder = folder or os.path.dirname(paths[0])
    if any(os.path.dirname(p) != os.path.dirname(paths[0]) for p in paths) or not os.access(folder, os.W_OK): folder = GLib.get_home_dir()
    if fmt is None: fmt = "zip" if archives.available("zip") else "tar.gz"
    ext = next(e for k, _, e in archives.FORMATS if k == fmt)
    base = name or (split_ext(os.path.basename(paths[0]), os.path.isdir(paths[0]))[0] if len(paths) == 1 else "Archive")
    if base.lower().endswith(ext): base = base[:-len(ext)]
    out = free_name(Gio.File.new_for_path(folder), base + ext)
    src = os.path.dirname(paths[0])
    names = [("./" if r.startswith("-") else "") + r for r in (os.path.relpath(p, src) for p in paths)]
    argv = archives.make_command(fmt, out.get_path(), names, level, password, hidden)

    def work(job):
        import subprocess
        p = subprocess.Popen(argv, cwd=src, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env=dict(os.environ, LC_ALL="C.UTF-8"))
        err = []
        t = threading.Thread(target=lambda: err.append(p.stderr.read()), daemon=True); t.start()
        while p.poll() is None:
            if job.cancel.is_cancelled(): p.terminate(); p.wait(); _unlink(out.get_path()); raise Stop()
            time.sleep(.1)
        t.join(1); p.stderr.close()
        if p.returncode and not (argv[0].endswith(("7z", "7za", "7zz")) and p.returncode == 1 and exists(out)):
            _unlink(out.get_path())
            raise GLib.Error.new_literal(Gio.io_error_quark(), (err[0] if err else b"").decode(errors="replace").strip()[-400:] or "The archive could not be made.", E.FAILED)
    return Job("Compressing " + (plural(len(paths), "item") if len(paths) > 1 else "“%s”" % os.path.basename(paths[0])), "Compressing", work, parent,
               lambda j: (history.push("Compress", lambda: trash([out.get_uri()], parent, record=False)), _shown(out, parent)) if exists(out) else None)


def _shown(out, parent):
    """Select the new archive in the window it was made from."""
    sel = getattr(parent, "select_later", None)
    if sel: sel([out.get_uri()])


def convert_images(paths, kind, parent=None, quality=90):
    """Copies of pictures in another format, beside them."""
    from .. import pictures
    made = []

    def work(job):
        bad = []
        job.items = len(paths)
        for k, p in enumerate(paths):
            job.check()
            job.count, job.current = k, os.path.basename(p)
            try: made.append(pictures.convert(p, kind, quality))
            except (GLib.Error, OSError, ValueError) as e: bad.append("%s: %s" % (os.path.basename(p), pictures.explain(e)))
        if bad: raise GLib.Error.new_literal(Gio.io_error_quark(), "\n".join(bad[:6]) + ("\n…" if len(bad) > 6 else ""), E.FAILED)
    label = next(t for k, t, _ in pictures.FORMATS if k == kind)

    def done(j):
        if not made: return
        uris = [GLib.filename_to_uri(m) for m in made]
        history.push("Convert", lambda: trash(uris, parent, record=False))
        sel = getattr(parent, "select_later", None)
        if sel: sel(uris)
    return Job("Converting " + (plural(len(paths), "picture") if len(paths) > 1 else "“%s”" % os.path.basename(paths[0])) + " to " + label, "Converting", work, parent, done)


def _unlink(p):
    try: os.unlink(p)
    except OSError: pass
