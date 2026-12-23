"""What is inside an archive, and taking some of it out. Used by Expander's contents
window and the Finder's preview; making archives is in finder/ops.py."""
import os
import re
import shutil
import subprocess
import tarfile
import zipfile
from datetime import datetime

ZIPS = (".zip", ".jar", ".cbz", ".epub", ".xpi", ".apk", ".odt", ".ods", ".odp", ".docx", ".xlsx", ".pptx")
TARS = {".tar": "", ".tar.gz": "gz", ".tgz": "gz", ".tar.bz2": "bz2", ".tbz": "bz2", ".tbz2": "bz2", ".tar.xz": "xz", ".txz": "xz", ".tar.lzma": "xz"}
ZSTD_TARS = (".tar.zst", ".tzst")
SINGLE = {".gz": "gzip", ".bz2": "bzip2", ".xz": "xz", ".zst": "zstd", ".lzma": "xz"}
LIMIT = 200000                     # entries listed at most


class NeedPassword(Exception): pass
class Trouble(Exception): pass


class Entry:
    __slots__ = ("name", "size", "packed", "mtime", "is_dir", "locked")

    def __init__(self, name, size=0, mtime=None, is_dir=False, packed=None, locked=False):
        self.name, self.size, self.mtime, self.is_dir, self.packed, self.locked = name.strip("/"), size, mtime, is_dir, packed, locked

    def __repr__(self): return "Entry(%r, %r%s)" % (self.name, self.size, ", dir" if self.is_dir else "")


def seven():
    return shutil.which("7z") or shutil.which("7zz") or shutil.which("7za")


def kind(path):
    low = path.lower()
    if low.endswith(ZIPS): return "zip"
    if low.endswith(ZSTD_TARS): return "tarzst"
    if any(low.endswith(e) for e in TARS): return "tar"
    if low.endswith(".deb"): return "deb"
    if any(low.endswith(e) for e in SINGLE): return "single"
    return "other"


def single_name(path):
    n = os.path.basename(path)
    for e in SINGLE:
        if n.lower().endswith(e): return n[:-len(e)] or n
    return n


def safe(name):
    """No absolute paths, no climbing out with '..'."""
    parts = [p for p in name.replace("\\", "/").split("/") if p not in ("", ".")]
    return "/".join(parts) if parts and ".." not in parts else None


def _from_tar(tf):
    out = []
    for m in tf:
        n = safe(m.name)
        if n: out.append(Entry(n, m.size, datetime.fromtimestamp(m.mtime) if m.mtime else None, m.isdir()))
        if len(out) >= LIMIT: break
    return out


def _stream(cmd):
    return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL)


def _seven_list(path, password=None):
    s = seven()
    if not s:
        if shutil.which("bsdtar"):
            out = subprocess.run(["bsdtar", "-tf", path], capture_output=True, timeout=120)
            if out.returncode: raise Trouble(out.stderr.decode(errors="replace").strip()[-300:] or "The archive could not be read.")
            return [Entry(n, is_dir=n.endswith("/")) for n in out.stdout.decode(errors="replace").splitlines() if safe(n)][:LIMIT]
        raise Trouble("Install the package “7zip” to look inside this kind of archive.")
    out = subprocess.run([s, "l", "-slt", "-ba", "-p" + (password or ""), path], capture_output=True, timeout=120, env=dict(os.environ, LC_ALL="C.UTF-8"))
    text = out.stdout.decode(errors="replace"); err = out.stderr.decode(errors="replace")
    if "Wrong password" in err or "Can not open encrypted archive" in err or ("password" in err.lower() and not text.strip()): raise NeedPassword()
    if out.returncode and not text.strip(): raise Trouble((err.strip().splitlines() or ["The archive could not be read."])[-1][:300])
    entries = []
    for block in re.split(r"\n\s*\n", text):
        f = dict(l.split(" = ", 1) for l in block.splitlines() if " = " in l)
        n = safe(f.get("Path", ""))
        if not n: continue
        try: when = datetime.strptime(f.get("Modified", "")[:19], "%Y-%m-%d %H:%M:%S")
        except ValueError: when = None
        size = int(f["Size"]) if f.get("Size", "").isdigit() else 0
        packed = int(f["Packed Size"]) if f.get("Packed Size", "").isdigit() else None
        entries.append(Entry(n, size, when, f.get("Folder") == "+" or "D" in f.get("Attributes", "")[:1], packed, f.get("Encrypted") == "+"))
        if len(entries) >= LIMIT: break
    return entries


def list_entries(path, password=None):
    """Every file and folder in the archive, folders implied by paths added."""
    k = kind(path)
    try:
        if k == "zip":
            with zipfile.ZipFile(path) as z:
                out = []
                for i in z.infolist()[:LIMIT]:
                    n = safe(i.filename)
                    if not n: continue
                    try: when = datetime(*i.date_time)
                    except ValueError: when = None
                    out.append(Entry(n, i.file_size, when, i.is_dir(), i.compress_size, bool(i.flag_bits & 1)))
        elif k == "tar":
            with tarfile.open(path, "r:*") as tf: out = _from_tar(tf)
        elif k in ("tarzst", "deb"):
            p = _stream(["zstd", "-dc", path] if k == "tarzst" else ["dpkg-deb", "--fsys-tarfile", path])
            try:
                with tarfile.open(fileobj=p.stdout, mode="r|") as tf: out = _from_tar(tf)
            finally: p.kill(); p.wait(); p.stdout.close()
        elif k == "single":
            size = 0
            if path.lower().endswith(".gz"):
                try: size = int(subprocess.run(["gzip", "-l", path], capture_output=True, text=True, timeout=30).stdout.splitlines()[1].split()[1])
                except (IndexError, ValueError, OSError): size = 0
            out = [Entry(single_name(path), size, datetime.fromtimestamp(os.path.getmtime(path)))]
        else: out = _seven_list(path, password)
    except (zipfile.BadZipFile, tarfile.TarError, EOFError) as e:
        if k == "zip" or k == "tar":
            try: out = _seven_list(path, password)
            except Trouble: raise Trouble("The archive is damaged or of an unknown kind. (%s)" % e)
        else: raise Trouble("The archive is damaged or of an unknown kind. (%s)" % e)
    have = {e.name for e in out}
    for e in list(out):                                   # folders that are only implied by the paths in them
        parts = e.name.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            d = "/".join(parts[:i])
            if d not in have: have.add(d); out.append(Entry(d, is_dir=True))
    return out


def summary(entries):
    files = [e for e in entries if not e.is_dir]
    return len(files), sum(e.size for e in files), any(e.locked for e in entries)


def wanted(entries, names):
    """The names chosen, with everything inside chosen folders."""
    pick = set()
    for n in names:
        pick.add(n)
        pre = n + "/"
        pick.update(e.name for e in entries if e.name.startswith(pre))
    return pick


def extract(path, names, out, password=None, entries=None):
    """Take the named entries (folders with what is in them) out into the folder out."""
    k = kind(path)
    entries = entries if entries is not None else list_entries(path, password)
    pick = wanted(entries, names)
    real_out = os.path.realpath(out)

    def place(n):
        d = os.path.realpath(os.path.join(out, n))
        if d != real_out and not d.startswith(real_out + "/"): raise Trouble("“%s” would land outside the folder." % n)
        return d
    if k == "zip":
        with zipfile.ZipFile(path) as z:
            if password: z.setpassword(password.encode())
            for i in z.infolist():
                n = safe(i.filename)
                if not n or n not in pick: continue
                dst = place(n)
                if i.is_dir(): os.makedirs(dst, exist_ok=True); continue
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                try:
                    with z.open(i) as src, open(dst, "wb") as f: shutil.copyfileobj(src, f)
                except NotImplementedError: return _seven_extract(path, pick, out, password)      # AES: 7-Zip reads it
                except RuntimeError as e:
                    if "password" in str(e).lower() or "encrypted" in str(e).lower(): raise NeedPassword()
                    raise Trouble(str(e))
        return
    if k in ("tar", "tarzst", "deb"):
        if k == "tar": tf = tarfile.open(path, "r:*"); p = None
        else:
            p = _stream(["zstd", "-dc", path] if k == "tarzst" else ["dpkg-deb", "--fsys-tarfile", path])
            tf = tarfile.open(fileobj=p.stdout, mode="r|")
        try:
            for m in tf:
                n = safe(m.name)
                if not n or n not in pick: continue
                place(n)
                m.name = n
                tf.extract(m, out, filter="data")
        except tarfile.FilterError as e: raise Trouble("Left out something unsafe: %s" % e)
        finally:
            tf.close()
            if p: p.kill(); p.wait(); p.stdout.close()
        return
    if k == "single":
        prog = next(v for e, v in SINGLE.items() if path.lower().endswith(e))
        with open(os.path.join(out, single_name(path)), "wb") as f:
            r = subprocess.run([prog, "-dc", path], stdout=f, stderr=subprocess.PIPE, timeout=3600)
        if r.returncode: raise Trouble(r.stderr.decode(errors="replace").strip()[-300:])
        return
    _seven_extract(path, pick, out, password)


def _seven_extract(path, pick, out, password=None):
    s = seven()
    if not s: raise Trouble("Install the package “7zip” to open this kind of archive.")
    files = [n for n in pick]
    lst = os.path.join(out, ".cheetah-list")
    with open(lst, "w") as f: f.write("\n".join(files) + "\n")
    try:
        r = subprocess.run([s, "x", "-y", "-bd", "-aoa", "-p" + (password or ""), "-o" + out, path, "-i@" + lst], capture_output=True, timeout=3600, env=dict(os.environ, LC_ALL="C.UTF-8"))
    finally:
        try: os.unlink(lst)
        except OSError: pass
    err = (r.stderr + r.stdout).decode(errors="replace")
    if "Wrong password" in err: raise NeedPassword()
    if r.returncode > 1: raise Trouble((r.stderr.decode(errors="replace").strip().splitlines() or ["The items could not be taken out."])[-1][:300])
    real = os.path.realpath(out)                          # 7-Zip already refuses to write outside; check links anyway
    for d, dirs, fs in os.walk(out):
        for x in dirs + fs:
            q = os.path.join(d, x)
            if os.path.islink(q):
                t = os.path.realpath(q)
                if t != real and not t.startswith(real + "/"): os.unlink(q)


# ---- making archives -------------------------------------------------------------------

FORMATS = (("zip", "ZIP", ".zip"), ("7z", "7-Zip", ".7z"), ("tar.gz", "tar.gz (gzip)", ".tar.gz"), ("tar.bz2", "tar.bz2 (bzip2)", ".tar.bz2"),
           ("tar.xz", "tar.xz (xz)", ".tar.xz"), ("tar.zst", "tar.zst (Zstandard)", ".tar.zst"), ("tar", "tar (not compressed)", ".tar"))
LEVELS = {"fast": {"zip": "1", "7z": "1", "gzip": "1", "bzip2": "1", "xz": "1", "zstd": "1"},
          "normal": {"zip": "6", "7z": "5", "gzip": "6", "bzip2": "9", "xz": "6", "zstd": "6"},
          "best": {"zip": "9", "7z": "9", "gzip": "9", "bzip2": "9", "xz": "9", "zstd": "19"}}
TAR_PROG = {"tar.gz": "gzip", "tar.bz2": "bzip2", "tar.xz": "xz", "tar.zst": "zstd"}


def available(fmt):
    if fmt == "zip": return bool(shutil.which("zip") or seven())
    if fmt == "7z": return bool(seven())
    return bool(shutil.which("tar")) and (fmt == "tar" or bool(shutil.which(TAR_PROG[fmt])))


def takes_password(fmt): return fmt in ("zip", "7z") and bool(seven() if fmt == "7z" else seven() or shutil.which("zip"))


def make_command(fmt, out, names, level="normal", password=None, hidden=True):
    """argv (run in the folder the names are in) that makes the archive out."""
    lv = LEVELS.get(level, LEVELS["normal"])
    if fmt == "zip":
        if password and seven():                         # AES rather than zip's own weak encryption
            return [seven(), "a", "-tzip", "-mx=" + lv["zip"], "-mem=AES256", "-p" + password, "-bd", "-y"] + ([] if hidden else ["-xr!.*"]) + [out, "--"] + names
        if shutil.which("zip"):
            return ["zip", "-r", "-y", "-q", "-" + lv["zip"]] + (["-P", password] if password else []) + [out] + names + ([] if hidden else ["-x", ".*", "*/.*"])
        return [seven(), "a", "-tzip", "-mx=" + lv["zip"], "-bd", "-y"] + ([] if hidden else ["-xr!.*"]) + [out, "--"] + names
    if fmt == "7z":
        return [seven(), "a", "-t7z", "-mx=" + lv["7z"], "-bd", "-y"] + (["-p" + password, "-mhe=on"] if password else []) + ([] if hidden else ["-xr!.*"]) + [out, "--"] + names
    argv = ["tar", "-c", "-f", out]
    if fmt != "tar":
        prog = TAR_PROG[fmt]
        argv += ["-I", "%s -%s%s" % (prog, lv[prog], " -T0" if prog in ("xz", "zstd") else "")]
    if not hidden: argv += ["--exclude=.*"]
    return argv + ["--"] + names
