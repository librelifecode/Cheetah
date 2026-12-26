"""What the Finder shows: items, and folders that watch themselves.

Besides real folders there are three made-up places: computer:/// (disks),
applications:/// and favorites:/// (the bookmarks every GTK file dialog shares)."""
import os
import re
import time

from gi.repository import Gio, GLib

from .. import appdb
from ..config import conf
from ..ui import human_size

ATTRS = ("standard::*,time::modified,time::access,time::created,access::*,unix::mode,unix::uid,unix::gid,unix::is-mountpoint,"
         "owner::*,id::filesystem,thumbnail::path,trash::*,metadata::*")
NOFOLLOW = Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS
VIRTUAL = ("computer", "applications", "favorites")
BATCH = 400


def natural(s):
    return [(0, int(p), "") if p.isdigit() else (1, 0, p) for p in re.split(r"(\d+)", s.casefold()) if p]


def file_for(where):
    return Gio.File.new_for_uri(where) if re.match(r"^[a-zA-Z][\w+.-]*:", where) and not os.path.exists(where) else Gio.File.new_for_path(os.path.abspath(os.path.expanduser(where)))


def scheme(uri): return uri.split(":", 1)[0]


def disk_name():
    """What the system disk is called, after the installed system."""
    try:
        with open("/etc/os-release") as f: d = dict(l.rstrip().split("=", 1) for l in f if "=" in l)
        return d.get("ID", "linux").strip('"').title() + " HD"
    except (OSError, ValueError): return "System HD"


class Item:
    broken = False                                                  # an alias whose original is gone

    def __init__(self, uri, name, icon, info=None, file=None, app=None, volume=None, mount=None, kind=None):
        self.uri, self.name, self.icon, self.info, self.app, self.volume, self.mount, self._kind = uri, name, icon, info, app, volume, mount, kind
        self.file = file or Gio.File.new_for_uri(uri)
        self.path = self.file.get_path()
        t = info.get_file_type() if info else None
        self.link = bool(info and info.get_is_symlink())
        self.is_dir = bool(volume or mount) or t in (Gio.FileType.DIRECTORY, Gio.FileType.MOUNTABLE) or (t == Gio.FileType.SHORTCUT and not app)
        if kind and not info: self.is_dir = not app
        self.hidden = bool(info and (info.get_is_hidden() or info.get_is_backup()))
        self.ctype = (info.get_content_type() if info else None) or ""
        self.size = info.get_size() if info and not self.is_dir else -1
        self.mtime = info.get_attribute_uint64("time::modified") if info else 0
        self.sort_name = natural(name)
        self.cache = {}                                             # drawing data kept by the views

    @classmethod
    def from_info(cls, file, info):
        name, icon = info.get_display_name(), info.get_icon()
        path, app = file.get_path(), None
        if name.endswith(".desktop") and path and not info.get_is_symlink() and info.get_size() < 1 << 20:
            try: app = Gio.DesktopAppInfo.new_from_filename(path)
            except TypeError: app = None
            if app and trusted(path, info):
                name, icon = app.get_name() or name, app.get_icon() or icon
            else: app = None
        it = cls(file.get_uri(), name, icon or Gio.ThemedIcon.new("text-x-generic"), info, file, app)
        if it.link:                                                 # behave like what it points to
            try:
                t = file.query_info(ATTRS, 0, None)
                it.is_dir, it.ctype, it.icon = t.get_file_type() == Gio.FileType.DIRECTORY, t.get_content_type() or it.ctype, t.get_icon() or it.icon
                it.size = -1 if it.is_dir else t.get_size()
            except GLib.Error: it.broken = True
        if path == GLib.get_home_dir(): it.icon = Gio.ThemedIcon.new("user-home")
        return it

    @property
    def target(self):
        """Where opening this folder leads."""
        t = self.info.get_attribute_string("standard::target-uri") if self.info else None
        if t: return t
        if self.mount: return self.mount.get_default_location().get_uri()
        return self.uri

    @property
    def real(self): return bool(self.info) and scheme(self.uri) not in VIRTUAL

    @property
    def writable(self): return bool(self.info and self.info.get_attribute_boolean("access::can-write"))

    @property
    def renamable(self): return self.real and self.info.get_attribute_boolean("access::can-rename") and not self.mount and not self.app and scheme(self.uri) != "trash"

    @property
    def fs(self): return self.info.get_attribute_string("id::filesystem") if self.info else None

    def kind(self):
        if self._kind: return self._kind
        if self.app: return "Application"
        if self.mount or self.volume: return "Volume"
        if self.link: return "Alias"
        if self.is_dir: return "Folder"
        return "Document" if self.ctype in ("", "application/octet-stream") else Gio.content_type_get_description(self.ctype)

    def emblem(self):
        if self.link: return "alias"
        if self.info and self.real and self.info.has_attribute("access::can-read") and not self.info.get_attribute_boolean("access::can-read"): return "locked"
        return None

    def size_text(self): return "--" if self.size < 0 else human_size(self.size)
    def date_text(self): return date_text(self.mtime) if self.mtime else "--"


def trusted(path, info):
    """Only show a launcher under its own name if it is installed or was marked executable."""
    if info.get_attribute_uint32("unix::mode") & 0o111: return True
    return any(path.startswith(os.path.join(d, "applications") + "/") for d in [GLib.get_user_data_dir()] + GLib.get_system_data_dirs())


def date_text(t):
    lt, now = time.localtime(t), time.localtime()
    hm = time.strftime("%H:%M" if conf.get("menubar", "clock_24h") else "%-I:%M %p", lt)
    if lt[:3] == now[:3]: return "Today, " + hm
    if time.time() - 2 * 86400 < t < time.time() and time.localtime(time.time() - 86400)[:3] == lt[:3]: return "Yesterday, " + hm
    return time.strftime("%a, %b %-d, %Y, ", lt) + hm


KEYS = {"name": lambda i: i.sort_name, "date": lambda i: (-i.mtime, i.sort_name), "size": lambda i: (-i.size, i.sort_name), "kind": lambda i: (i.kind().casefold(), i.sort_name)}


def ordered(items, by="name", reverse=False, folders_first=None):
    out = sorted(items, key=KEYS.get(by, KEYS["name"]), reverse=reverse)
    if conf.get("finder", "folders_first") if folders_first is None else folders_first: out.sort(key=lambda i: not i.is_dir)
    return out


def sorting():
    """How the Finder sorts: by what, and whether the other way round. Each window writes this down when it is changed."""
    return conf.get("finder", "sort"), conf.get("finder", "sort_reversed")


def files_in(folder, wanted):
    """The paths of the files in a folder for whose name wanted(name) holds, in the order of the Finder. Raises GLib.Error."""
    top, items = Gio.File.new_for_path(folder), []
    en = top.enumerate_children("standard::*,time::modified", NOFOLLOW, None)
    while True:
        i = en.next_file(None)
        if i is None: break
        if wanted(i.get_name()):
            it = Item.from_info(en.get_child(i), i)
            if not it.is_dir: it.path = os.path.join(folder, i.get_name()); items.append(it)
    en.close(None)
    return [it.path for it in ordered(items, *sorting(), folders_first=False)]


# --- favourites are the GTK bookmarks
def _bookmark_file(): return os.path.join(GLib.get_user_config_dir(), "gtk-3.0", "bookmarks")


def bookmarks():
    try:
        with open(_bookmark_file()) as f: rows = [l.rstrip("\n").split(" ", 1) for l in f if l.strip()]
    except OSError: rows = []
    return [(r[0], r[1] if len(r) > 1 else GLib.uri_unescape_string(r[0].rstrip("/").rsplit("/", 1)[-1], None) or r[0]) for r in rows]


def save_bookmarks(rows):
    os.makedirs(os.path.dirname(_bookmark_file()), exist_ok=True)
    tmp = _bookmark_file() + ".new"
    with open(tmp, "w") as f:
        for uri, name in rows:
            plain = GLib.uri_unescape_string(uri.rstrip("/").rsplit("/", 1)[-1], None)
            f.write(uri + ("" if name == plain else " " + name) + "\n")
    os.replace(tmp, _bookmark_file())


def add_bookmarks(uris):
    rows = bookmarks()
    have = {r[0] for r in rows}
    save_bookmarks(rows + [(u, file_for(u).get_basename() or u) for u in uris if u not in have])


def remove_bookmarks(uris): save_bookmarks([r for r in bookmarks() if r[0] not in uris])


# --- disks
def volumes():
    """Every disk worth showing: the system disk, then what is mounted or could be."""
    mon = Gio.VolumeMonitor.get()
    root = Gio.File.new_for_path("/")
    try: info = root.query_info(ATTRS, 0, None)
    except GLib.Error: info = None
    out = [Item("file:///", disk_name(), Gio.ThemedIcon.new("drive-harddisk-system"), info, root, kind="Volume")]
    out[0].is_dir = True
    seen = set()
    for m in mon.get_mounts():
        r = m.get_root()
        if m.is_shadowed() or r.get_uri() in seen or r.get_path() == "/": continue
        seen.add(r.get_uri())
        out.append(Item(r.get_uri(), m.get_name(), m.get_icon(), None, r, volume=m.get_volume(), mount=m, kind="Volume"))
    for v in mon.get_volumes():
        if v.get_mount() or not v.can_mount(): continue
        out.append(Item("volume:" + (v.get_uuid() or v.get_identifier("unix-device") or v.get_name()), v.get_name(), v.get_icon(), None, Gio.File.new_for_uri("computer:///"), volume=v, kind="Volume"))
    return out


# --- applications
def applications(sub=""):
    out, tools = [], []
    for a in appdb.db().visible():
        (tools if a.get_id() in appdb.UTILITIES or appdb.category(a) == "Utilities" else out).append(a)
    folder = Item("applications:///Utilities", "Utilities", Gio.ThemedIcon.new("folder-utilities"), kind="Folder")
    items = [app_item(a) for a in (tools if sub else out)]
    return items + ([folder] if tools and not sub else [])


def app_item(a):
    p = a.get_filename()
    return Item(Gio.File.new_for_path(p).get_uri() if p else "applications:///" + a.get_id(), a.get_name(), a.get_icon() or Gio.ThemedIcon.new("application-x-executable"), None,
                Gio.File.new_for_path(p) if p else None, app=a, kind="Application")


TITLES = {"computer:///": "Computer", "applications:///": "Applications", "favorites:///": "Favorites", "trash:///": "Trash", "network:///": "Network", "file:///": None, "recent:///": "Recent Items"}


def title_of(uri):
    if uri == "file:///": return disk_name()
    if uri in TITLES: return TITLES[uri]
    f = file_for(uri)
    if scheme(uri) not in VIRTUAL + ("file",):
        try: return f.query_info("standard::display-name", 0, None).get_display_name()
        except GLib.Error: pass
    return GLib.filename_display_name(f.get_basename() or uri)


def icon_of(uri):
    names = {"computer:///": "computer", "applications:///": "folder-applications", "favorites:///": "folder-favorites", "trash:///": "user-trash", "network:///": "network-workgroup", "file:///": "drive-harddisk-system"}
    if uri in names: return Gio.ThemedIcon.new(names[uri])
    if scheme(uri) in VIRTUAL: return Gio.ThemedIcon.new("folder")
    try: return file_for(uri).query_info("standard::icon", 0, None).get_icon()
    except GLib.Error: return Gio.ThemedIcon.new("folder")


def parent_of(uri):
    if uri in ("computer:///",): return None
    if uri == "file:///" or uri in TITLES: return "computer:///"
    if scheme(uri) == "applications": return "applications:///"
    p = file_for(uri).get_parent()
    if p is None: return "computer:///"
    return p.get_uri()


class Folder:
    """A listing kept up to date. changed(folder) runs after every update."""

    def __init__(self, uri, changed, failed=None):
        self.uri, self.changed, self.failed = uri, changed, failed
        self.file = file_for(uri)
        self.items, self.loading, self.error, self.free, self.closed = {}, True, None, None, False
        self.cancel = Gio.Cancellable()
        self.monitor, self._dirty, self._timer, self._hooks = None, {}, 0, []
        self.load()

    def load(self):
        s = scheme(self.uri)
        if s == "computer":
            mon = Gio.VolumeMonitor.get()
            if not self._hooks: self._hooks = [(mon, mon.connect(n, lambda *a: self.later())) for n in ("mount-added", "mount-removed", "mount-changed", "volume-added", "volume-removed", "volume-changed")]
            net = Item("network:///", "Network", Gio.ThemedIcon.new("network-workgroup"), kind="Network")
            self.fill(volumes() + ([net] if "network" in Gio.Vfs.get_default().get_supported_uri_schemes() else []))
        elif s == "applications":
            if not self._hooks: self._hooks = [True]; appdb.db().listeners.append(self.later)
            self.fill(applications(self.uri.split("///", 1)[1]))
        elif s == "favorites":
            if not self.monitor:
                self.monitor = Gio.File.new_for_path(_bookmark_file()).monitor_file(0, None)
                self.monitor.connect("changed", lambda *a: self.later())
            out = []
            for uri, name in bookmarks():
                f = Gio.File.new_for_uri(uri)
                icon = icon_of(uri) if f.is_native() else Gio.ThemedIcon.new("folder-remote")
                out.append(Item(uri, name, icon, None, f, kind="Folder"))
            self.fill(out)
        else: self.start()

    def fill(self, items):
        self.items = {i.uri: i for i in items}
        self.loading = False
        GLib.idle_add(self.tell)

    def later(self, *a):
        if self.closed or self._timer: return
        self._timer = GLib.timeout_add(200, self._reload)

    def _reload(self): self._timer = 0; self.closed or self.load(); return False

    def tell(self):
        if not self.closed: self.changed(self)
        return False

    def reload(self):
        self.cancel.cancel(); self.cancel = Gio.Cancellable()
        self.loading, self.error = True, None
        self.load()

    # --- real folders
    def start(self):
        if not self.monitor:
            try:
                self.monitor = self.file.monitor_directory(Gio.FileMonitorFlags.WATCH_MOVES, None)
                self.monitor.set_rate_limit(250)
                self.monitor.connect("changed", self.event)
            except GLib.Error: self.monitor = None
        fresh, cancel = {}, self.cancel

        def opened(f, res):
            try: en = f.enumerate_children_finish(res)
            except GLib.Error as e: return self.fail(e)
            en.next_files_async(BATCH, GLib.PRIORITY_DEFAULT, cancel, more)

        def more(en, res):
            try: infos = en.next_files_finish(res)
            except GLib.Error as e: return self.fail(e)
            for i in infos:
                it = Item.from_info(en.get_child(i), i)
                fresh[it.uri] = self.keep(it)
            if infos:
                if len(fresh) == BATCH: self.items = dict(fresh); self.tell()          # show something soon
                en.next_files_async(BATCH, GLib.PRIORITY_DEFAULT, cancel, more)
            else:
                en.close_async(GLib.PRIORITY_LOW, None, None)
                self.items, self.loading = fresh, False
                self.space()
                self.tell()
        self.file.enumerate_children_async(ATTRS, NOFOLLOW if scheme(self.uri) == "file" else 0, GLib.PRIORITY_DEFAULT, cancel, opened)

    def fail(self, e):
        if e.matches(Gio.io_error_quark(), Gio.IOErrorEnum.CANCELLED) or self.closed: return
        self.items, self.loading, self.error = {}, False, e
        if self.failed: self.failed(self, e)
        self.tell()

    def keep(self, new):
        """Reuse the drawing data of an unchanged file."""
        old = self.items.get(new.uri)
        if old and old.mtime == new.mtime and old.size == new.size and old.name == new.name: new.cache = old.cache
        return new

    def space(self):
        def got(f, res):
            try: i = f.query_filesystem_info_finish(res)
            except GLib.Error: return
            if i.has_attribute("filesystem::free"): self.free = i.get_attribute_uint64("filesystem::free"); self.tell()
        self.file.query_filesystem_info_async("filesystem::free", GLib.PRIORITY_LOW, self.cancel, got)

    def event(self, mon, f, other, kind):
        E = Gio.FileMonitorEvent
        if kind == E.ATTRIBUTE_CHANGED and f.equal(self.file): return
        if kind in (E.DELETED, E.UNMOUNTED) and f.equal(self.file): self.gone(); return
        for x in (f, other):
            if x: self._dirty[x.get_uri()] = x
        if not self._timer: self._timer = GLib.timeout_add(120, self.update)

    def gone(self):
        self.error = GLib.Error.new_literal(Gio.io_error_quark(), "The folder is no longer there.", Gio.IOErrorEnum.NOT_FOUND)
        self.items = {}
        if self.failed: self.failed(self, self.error)

    def update(self):
        self._timer = 0
        dirty, self._dirty = self._dirty, {}
        if self.closed: return False
        if len(dirty) > 60 or scheme(self.uri) != "file": self.start(); return False
        for uri, f in dirty.items():
            if not f.has_parent(self.file): self.items.pop(uri, None); continue
            try: self.items[uri] = self.keep(Item.from_info(f, f.query_info(ATTRS, NOFOLLOW, None)))
            except GLib.Error: self.items.pop(uri, None)
        self.space()
        self.tell()
        return False

    def close(self):
        self.closed = True
        self.cancel.cancel()
        if self.monitor: self.monitor.cancel()
        for h in self._hooks:
            if h is True:
                if self.later in appdb.db().listeners: appdb.db().listeners.remove(self.later)
            else: h[0].disconnect(h[1])
        self._hooks = []

    def shown(self, hidden=None):
        hidden = conf.get("finder", "show_hidden") if hidden is None else hidden
        return [i for i in self.items.values() if hidden or not i.hidden]
