"""The photo library behind Photos: storage, albums, import and dates. No widgets.

<library>/Originals/YYYY/YYYY-MM-DD/ holds the pictures; <library>/library.json
remembers the rest. The pictures are the truth: the index can be rebuilt from them."""
import datetime
import hashlib
import json
import os
import struct
import threading
import time

from gi.repository import Gio, GLib

VERSION = 1
PICTURES = {".jpg", ".jpeg", ".jpe", ".png", ".gif", ".bmp", ".tif", ".tiff", ".webp", ".heic", ".heif", ".avif", ".dng", ".cr2", ".cr3", ".nef", ".arw", ".orf", ".rw2", ".raf"}
MOVIES = {".mp4", ".mov", ".m4v", ".avi", ".mkv", ".webm", ".3gp", ".mts", ".m2ts", ".mpg", ".mpeg"}
ATTRS = "standard::name,standard::type,standard::size,standard::is-hidden,time::modified"
CHUNK = 1 << 20


def is_movie(name): return os.path.splitext(name)[1].lower() in MOVIES
def is_media(name): return os.path.splitext(name)[1].lower() in PICTURES | MOVIES


def default_root():
    pictures = GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_PICTURES) or os.path.join(GLib.get_home_dir(), "Pictures")
    return os.path.join(pictures, "Photos Library")


# --- EXIF
def _tiff(b):
    """(date taken or None, orientation, embedded thumbnail bytes or None) of a TIFF block."""
    order = {b"II": "<", b"MM": ">"}.get(b[:2])
    if not order or len(b) < 8 or struct.unpack_from(order + "H", b, 2)[0] != 42: return None, 1, None

    def ifd(at):
        tags = {}
        if not 8 <= at <= len(b) - 2: return tags, 0
        n = struct.unpack_from(order + "H", b, at)[0]
        for i in range(min(n, 500)):
            e = at + 2 + 12 * i
            if e + 12 > len(b): return tags, 0
            tag, kind, count = struct.unpack_from(order + "HHI", b, e)
            if kind == 2:                                             # text, inline when it fits in four bytes
                off = e + 8 if count <= 4 else struct.unpack_from(order + "I", b, e + 8)[0]
                tags[tag] = b[off:off + min(count, 64)]
            elif kind == 3: tags[tag] = struct.unpack_from(order + "H", b, e + 8)[0]
            elif kind == 4: tags[tag] = struct.unpack_from(order + "I", b, e + 8)[0]
        end = at + 2 + 12 * n
        return tags, struct.unpack_from(order + "I", b, end)[0] if end + 4 <= len(b) else 0

    first, second = ifd(struct.unpack_from(order + "I", b, 4)[0])
    sub = first.get(0x8769)
    exif = ifd(sub)[0] if isinstance(sub, int) else {}
    date = None
    text = exif.get(0x9003)
    if isinstance(text, bytes):
        try: date = datetime.datetime.strptime(text.split(b"\0")[0].decode("ascii").strip(), "%Y:%m:%d %H:%M:%S")
        except (ValueError, UnicodeDecodeError): pass
    o = first.get(0x0112)
    thumb = None
    if second:
        t = ifd(second)[0]
        off, n = t.get(0x0201), t.get(0x0202)
        if isinstance(off, int) and isinstance(n, int) and 0 < n and off + n <= len(b) and b[off:off + 2] == b"\xff\xd8": thumb = b[off:off + n]
    return date, o if isinstance(o, int) and 1 <= o <= 8 else 1, thumb


def exif_bytes(head):
    """The same from the first part of a file (JPEG, TIFF, or HEIC that carries a plain Exif block)."""
    try:
        if head[:2] == b"\xff\xd8":
            i = 2
            while i + 4 <= len(head) and head[i] == 0xff:
                marker = head[i + 1]
                if marker == 0xff: i += 1; continue
                if marker in (0xd9, 0xda): break
                if marker == 0x01 or 0xd0 <= marker <= 0xd8: i += 2; continue
                n = struct.unpack_from(">H", head, i + 2)[0]
                if marker == 0xe1 and head[i + 4:i + 10] == b"Exif\0\0": return _tiff(head[i + 10:i + 2 + n])
                i += 2 + max(n, 2)
        elif head[:2] in (b"II", b"MM"): return _tiff(head)
        elif head[4:8] == b"ftyp":
            i = head.find(b"Exif\0\0")
            while i >= 0:
                if head[i + 6:i + 8] in (b"II", b"MM"): return _tiff(head[i + 6:])
                i = head.find(b"Exif\0\0", i + 6)
    except (struct.error, IndexError, OverflowError): pass
    return None, 1, None


def exif(path):
    try:
        with open(path, "rb") as f: return exif_bytes(f.read(512 * 1024))
    except OSError: return None, 1, None


# --- files
def hash_file(path, stop=lambda: False):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            if stop(): raise Cancelled
            block = f.read(CHUNK)
            if not block: return h.hexdigest()
            h.update(block)


class Cancelled(Exception): pass


def walk(gfile, stop=lambda: False, errors=None, depth=0):
    """Every picture and movie in or under a Gio.File, as (file, info).  Works on cameras and phones too."""
    try:
        if stop(): return
        info = gfile.query_info(ATTRS, Gio.FileQueryInfoFlags.NONE, None)
        if info.get_file_type() != Gio.FileType.DIRECTORY:
            if is_media(info.get_name()): yield gfile, info
            return
        children = gfile.enumerate_children(ATTRS, Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, None)
        kids = sorted(children, key=lambda i: i.get_name())
        children.close(None)
    except GLib.Error as e:
        if errors is not None: errors.append((gfile.get_parse_name(), e.message))
        return
    for i in kids:
        if stop(): return
        if i.get_name().startswith("."): continue
        child = gfile.get_child(i.get_name())
        if i.get_file_type() == Gio.FileType.DIRECTORY:
            if depth < 12: yield from walk(child, stop, errors, depth + 1)
        elif is_media(i.get_name()):
            if i.get_file_type() == Gio.FileType.SYMBOLIC_LINK:
                try: i = child.query_info(ATTRS, Gio.FileQueryInfoFlags.NONE, None)
                except GLib.Error: continue
            if i.get_file_type() == Gio.FileType.REGULAR: yield child, i


def camera_folders(root, stop=lambda: False):
    """The DCIM folders of a card, camera or phone: at the top, or one or two folders down."""
    found, level = [], [root]
    for depth in range(3):
        below = []
        for folder in level:
            if stop(): return found
            try:
                for i in folder.enumerate_children("standard::name,standard::type", Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, None):
                    if i.get_file_type() != Gio.FileType.DIRECTORY or i.get_name().startswith("."): continue
                    (found if i.get_name().upper() == "DCIM" else below).append(folder.get_child(i.get_name()))
            except GLib.Error: pass
        if found: return found
        level = below[:40]
    return found


def free_name(folder, name):
    stem, ext = os.path.splitext(name)
    n, out = 1, os.path.join(folder, name)
    while os.path.lexists(out): n += 1; out = os.path.join(folder, "%s-%d%s" % (stem, n, ext))
    return out


def place(tmp, folder, name):
    """Move tmp into folder under a name that is free; nothing is ever overwritten."""
    while True:
        out = free_name(folder, name)
        try: os.link(tmp, out)
        except FileExistsError: continue
        except OSError:                                               # a disk without hard links
            if os.path.lexists(out): continue
            os.rename(tmp, out); return out
        os.unlink(tmp); return out


class Report:
    def __init__(self):
        self.added, self.present, self.duplicates, self.failed, self.verified, self.cancelled = [], [], 0, [], [], False


class Library:
    def __init__(self, root=None):
        self.root = os.path.abspath(os.path.expanduser(root or default_root()))
        self.originals = os.path.join(self.root, "Originals")
        self.index = os.path.join(self.root, "library.json")
        self.incoming = os.path.join(self.root, ".incoming")
        self.lock = threading.RLock()
        self.photos, self.albums, self.last_import = {}, {}, []
        self.dirty, self.readonly, self.damaged = False, False, None
        self.load()

    # --- the index
    def load(self):
        try:
            with open(self.index, encoding="utf-8") as f: d = json.load(f)
            if d["version"] > VERSION: self.readonly = True
            photos = {k: dict(v) for k, v in d["photos"].items() if self._inside(k)}
            for p in photos.values():
                p["hash"] + ""; p["date"] + ""; p["added"] + 0
            albums = {str(n): [k for k in keys] for n, keys in d.get("albums", {}).items()}
            self.photos, self.albums, self.last_import = photos, albums, list(d.get("last_import", []))
        except FileNotFoundError: pass
        except OSError: self.readonly = True                            # never write over what could not be read
        except (ValueError, KeyError, TypeError, AttributeError):
            try:
                self.damaged = free_name(self.root, "library.json.damaged")
                os.replace(self.index, self.damaged)
                self.dirty = True
            except OSError: self.readonly = True

    def _inside(self, key):
        return not os.path.isabs(key) and ".." not in key.split("/") and key.startswith("Originals/")

    def save(self):
        with self.lock:
            if self.readonly or not self.dirty: return
            os.makedirs(self.root, exist_ok=True)
            tmp = "%s.%d.tmp" % (self.index, os.getpid())
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump({"version": VERSION, "photos": self.photos, "albums": self.albums, "last_import": self.last_import}, f, ensure_ascii=False, indent=1)
                f.flush(); os.fsync(f.fileno())
            os.replace(tmp, self.index)
            self.dirty = False

    def path(self, key): return os.path.join(self.root, key)
    def key_of(self, path): return os.path.relpath(path, self.root)

    def _record(self, path, digest, added, original=None):
        st = os.stat(path)
        date, _o, _t = exif(path)
        if date is None: date = datetime.datetime.fromtimestamp(st.st_mtime)
        return dict(hash=digest, date=date.replace(microsecond=0).isoformat(), added=added, favourite=False, rotate=0, size=st.st_size, mtime=st.st_mtime, name=original or os.path.basename(path))

    def scan(self, stop=lambda: False):
        """Drop what has gone from the disk, and pick up what someone put in by hand."""
        try:                                                        # half copies from an import that was cut off
            for n in os.listdir(self.incoming): os.unlink(os.path.join(self.incoming, n))
        except OSError: pass
        if not os.path.isdir(self.originals): return                   # an unplugged disk must not empty the index
        found = {}
        def complain(e): raise e
        try:
            for folder, dirs, files in os.walk(self.originals, onerror=complain):
                dirs[:] = [d for d in dirs if not d.startswith(".")]
                for n in files:
                    if not n.startswith(".") and is_media(n):
                        p = os.path.join(folder, n)
                        if os.path.isfile(p): found[self.key_of(p)] = p
        except OSError: return
        with self.lock:
            gone = {k: self.photos.pop(k) for k in list(self.photos) if k not in found}
        by_hash = {v["hash"]: k for k, v in gone.items()}
        for key, p in sorted(found.items()):
            if stop(): break
            old = self.photos.get(key)
            try:
                st = os.stat(p)
                if old and old.get("size") == st.st_size and abs(old.get("mtime", 0) - st.st_mtime) < 2: continue
                digest = hash_file(p, stop)
                new = self._record(p, digest, old["added"] if old else time.time())
            except (OSError, Cancelled): continue
            was = old or gone.get(by_hash.get(digest))
            if was: new.update({f: was[f] for f in ("added", "favourite", "rotate", "name") if f in was})
            with self.lock:
                self.photos[key] = new
                if not old and digest in by_hash:                      # moved by hand: it stays in its albums
                    moved = by_hash.pop(digest)
                    gone.pop(moved, None)
                    for keys in self.albums.values(): keys[:] = [key if k == moved else k for k in keys]
                    self.last_import = [key if k == moved else k for k in self.last_import]
                self.dirty = True
        with self.lock:
            for keys in list(self.albums.values()) + [self.last_import]:
                kept = [k for k in keys if k in self.photos]
                if kept != keys: keys[:] = kept; self.dirty = True
            if gone: self.dirty = True

    # --- import
    def import_files(self, files, album=None, stop=lambda: False, progress=None):
        """Copy the Gio.Files (files only) into the library. report.verified lists the
        sources whose bytes are known to be safely in the library."""
        r = Report()
        with self.lock:
            hashes = {v["hash"]: k for k, v in self.photos.items()}
        now = time.time()
        for n, src in enumerate(files):
            if progress: progress(n, len(files), src.get_basename())
            try:
                if stop(): raise Cancelled
                key, new, size = self._import_one(src, hashes, now, stop)
                if new: r.added.append(key)
                else: r.duplicates += 1
                r.present.append(key)
                r.verified.append((src, size, self.photos[key]["hash"]))
            except Cancelled: r.cancelled = True; break
            except (GLib.Error, OSError) as e: r.failed.append((src.get_basename(), getattr(e, "message", None) or getattr(e, "strerror", None) or str(e)))
            if n % 50 == 49: self._try_save()
        with self.lock:
            if r.added: self.last_import = list(r.added); self.dirty = True
            if album is not None and album in self.albums: self.add_to_album(album, r.present)
        self._try_save()
        if progress: progress(len(files), len(files), "")
        return r

    def _try_save(self):
        try: self.save()
        except OSError: pass

    def _import_one(self, src, hashes, now, stop):
        info = src.query_info(ATTRS, Gio.FileQueryInfoFlags.NONE, None)
        name, size, mtime = src.get_basename(), info.get_size(), info.get_attribute_uint64("time::modified")
        if not is_media(name): raise OSError(0, "This is not a picture or a movie.")
        os.makedirs(self.incoming, exist_ok=True)
        tmp = os.path.join(self.incoming, "%d-%d-%s" % (os.getpid(), threading.get_ident(), name[-80:]))
        try:
            h, total = hashlib.sha256(), 0
            stream = src.read(None)
            try:
                with open(tmp, "wb") as out:
                    while True:
                        if stop(): raise Cancelled
                        block = stream.read_bytes(CHUNK, None).get_data()
                        if not block: break
                        out.write(block); h.update(block); total += len(block)
                    out.flush(); os.fsync(out.fileno())
            finally: stream.close(None)
            digest = h.hexdigest()
            if total != size or os.path.getsize(tmp) != size or hash_file(tmp, stop) != digest: raise OSError(0, "The copy does not match the original.")
            have = hashes.get(digest)
            if have and have in self.photos:
                try:
                    if hash_file(self.path(have), stop) == digest: return have, False, size
                except OSError: pass
            if mtime: os.utime(tmp, (mtime, mtime))
            date = exif(tmp)[0]
            if date is None: date = datetime.datetime.fromtimestamp(mtime or now)
            folder = os.path.join(self.originals, "%04d" % date.year, date.strftime("%Y-%m-%d") if date.year >= 1000 else "%04d-%02d-%02d" % (date.year, date.month, date.day))
            os.makedirs(folder, exist_ok=True)
            out = os.path.join(folder, name)
            if os.path.isfile(out) and os.path.getsize(out) == size and hash_file(out, stop) == digest: new = False   # put there by hand
            else: out, new = place(tmp, folder, name), True
            key = self.key_of(out)
            record = self._record(out, digest, now, name)
            with self.lock:
                new = new or key not in self.photos
                self.photos.setdefault(key, record)
                self.dirty = True
            hashes[digest] = key
            return key, new, size
        finally:
            if os.path.lexists(tmp): os.unlink(tmp)

    def delete_sources(self, verified, stop=lambda: False):
        """Delete originals from a camera once their copies are verified: (deleted, failures)."""
        with self.lock:
            have = {v["hash"]: k for k, v in self.photos.items()}
        deleted, failed = 0, []
        for src, size, digest in verified:
            if stop(): break
            try:
                if digest not in have or hash_file(self.path(have[digest])) != digest: raise OSError(0, "The copy in the library could not be checked.")
                if src.query_info("standard::size", Gio.FileQueryInfoFlags.NONE, None).get_size() != size: raise OSError(0, "The original has changed.")
                path = src.get_path()
                if path and os.path.realpath(path).startswith(os.path.realpath(self.root) + os.sep): continue
                src.delete(None); deleted += 1
            except (GLib.Error, OSError) as e: failed.append((src.get_basename(), getattr(e, "message", None) or str(e)))
        return deleted, failed

    # --- photos
    def known(self):
        """(name, size) of everything imported, to mark what a camera has that is here already."""
        with self.lock: return {(v.get("name", "").casefold(), v.get("size")) for v in self.photos.values()}

    def select(self, source="all", sort="taken", search=""):
        """Keys in "all", "favourites", "last" or ("album", name), sorted and filtered."""
        with self.lock:
            if source == "favourites": keys = [k for k, v in self.photos.items() if v.get("favourite")]
            elif source == "last": keys = [k for k in self.last_import if k in self.photos]
            elif isinstance(source, tuple): keys = [k for k in self.albums.get(source[1], []) if k in self.photos]
            else: keys = list(self.photos)
            words = search.casefold().split()
            if words:
                inside = {}
                for n, ks in self.albums.items():
                    for k in ks: inside.setdefault(k, []).append(n)
                keys = [k for k in keys if all(w in self._words(k, inside) for w in words)]
            order = {"name": lambda k: (os.path.basename(k).casefold(), k), "added": lambda k: (self.photos[k]["added"], self.photos[k]["date"], k)}.get(sort, lambda k: (self.photos[k]["date"], os.path.basename(k).casefold()))
            return sorted(keys, key=order)

    def _words(self, k, inside):
        date = self.photos[k]["date"]
        try: long = datetime.datetime.fromisoformat(date).strftime("%d %B %Y %A")
        except ValueError: long = ""
        return " ".join([os.path.basename(k), self.photos[k].get("name", ""), date[:10], long] + inside.get(k, [])).casefold()

    def set_favourite(self, keys, on):
        with self.lock:
            for k in keys:
                if k in self.photos: self.photos[k]["favourite"] = bool(on); self.dirty = True

    def rotate(self, keys, degrees):
        """Clockwise, remembered in the index; the file is not touched."""
        with self.lock:
            for k in keys:
                if k in self.photos: self.photos[k]["rotate"] = (self.photos[k].get("rotate", 0) + degrees) % 360; self.dirty = True

    def trash(self, keys, trasher=None):
        """Move to the Trash and forget: returns the failures."""
        trasher = trasher or (lambda p: Gio.File.new_for_path(p).trash(None))
        failed = []
        for k in list(keys):
            try: trasher(self.path(k))
            except (GLib.Error, OSError) as e:
                failed.append((os.path.basename(k), getattr(e, "message", None) or str(e))); continue
            with self.lock:
                self.photos.pop(k, None)
                for ks in list(self.albums.values()) + [self.last_import]:
                    if k in ks: ks.remove(k)
                self.dirty = True
        return failed

    def export(self, keys, folder):
        failed = []
        for k in keys:
            tmp = os.path.join(folder, ".export-%d.tmp" % os.getpid())
            try:
                src = Gio.File.new_for_path(self.path(k))
                src.copy(Gio.File.new_for_path(tmp), Gio.FileCopyFlags.OVERWRITE, None, None, None)
                place(tmp, folder, os.path.basename(k))
            except (GLib.Error, OSError) as e:
                failed.append((os.path.basename(k), getattr(e, "message", None) or str(e)))
                if os.path.lexists(tmp): os.unlink(tmp)
        return failed

    # --- albums
    def new_album(self, name="Untitled Album"):
        with self.lock:
            name = name.strip() or "Untitled Album"
            out, n = name, 1
            while out in self.albums: n += 1; out = "%s %d" % (name, n)
            self.albums[out] = []; self.dirty = True
            return out

    def rename_album(self, old, new):
        with self.lock:
            new = new.strip()
            if not new or new == old or old not in self.albums or new in self.albums: return old
            self.albums = {new if n == old else n: k for n, k in self.albums.items()}; self.dirty = True
            return new

    def delete_album(self, name):
        with self.lock:
            if self.albums.pop(name, None) is not None: self.dirty = True

    def add_to_album(self, name, keys):
        with self.lock:
            album = self.albums.get(name)
            if album is None: return
            for k in keys:
                if k in self.photos and k not in album: album.append(k); self.dirty = True

    def remove_from_album(self, name, keys):
        with self.lock:
            album = self.albums.get(name, [])
            kept = [k for k in album if k not in set(keys)]
            if len(kept) != len(album): album[:] = kept; self.dirty = True
