"""Icon themes fetched from GitHub.

A theme comes from a stranger, so it is treated that way. It is fetched over HTTPS from
GitHub only, nothing in it is run, and only its PNG and SVG pictures are kept, within
limits of size and number. Links may only lead to other pictures of the same theme, and
index.theme is written anew from the few values that are needed.

A repository goes into ~/.local/share/cheetah/icon-themes/OWNER.NAME, and each theme found
in it gets a link in ~/.local/share/icons, where every program looks. The link's name
starts with "github.", so it can never stand in for a theme of the system."""
import glob
import hashlib
import http.client
import os
import posixpath
import re
import shutil
import ssl
import struct
import tarfile
import tempfile
import threading
import time
import urllib.error
import urllib.request
import zlib
from urllib.parse import quote, unquote, urlsplit

from gi.repository import GdkPixbuf, Gio, GLib

PREFIX = "github."
HOSTS = ("github.com", "codeload.github.com")
MAX_DOWNLOAD, MAX_UNPACKED, MAX_ENTRIES = 300 << 20, 1 << 30, 300000
MAX_PICTURE, MAX_PIXELS, MAX_INDEX, MAX_THEMES = 2 << 20, 1024, 1 << 20, 16
FOLDERS = dict(actions="Actions", apps="Applications", categories="Categories", devices="Devices", emblems="Emblems", mimetypes="MimeTypes", places="Places", status="Status")
CONTEXTS = re.compile(r"[A-Za-z ]{1,40}")

# Cheetah's own icon names, and the usual names under which a theme may have something fitting.
# Where it has nothing, Cheetah's own drawing stays.
ALIASES = {
    "cheetah": "distributor-logo start-here",
    "cheetah-logo": "distributor-logo start-here",
    "cheetah-about": "computer",
    "cheetah-finder": "system-file-manager file-manager org.gnome.Nautilus",
    "cheetah-preferences": "preferences-system preferences-desktop gnome-control-center",
    "cheetah-calculator": "accessories-calculator gnome-calculator org.gnome.Calculator",
    "cheetah-textedit": "accessories-text-editor text-editor org.gnome.TextEditor",
    "cheetah-keycaps": "accessories-character-map gucharmap gnome-character-map",
    "cheetah-grab": "applets-screenshooter gnome-screenshot org.gnome.Screenshot",
    "cheetah-calendar": "office-calendar calendar x-office-calendar org.gnome.Calendar",
    "cheetah-dictionary": "accessories-dictionary gnome-dictionary",
    "cheetah-terminal": "utilities-terminal terminal org.gnome.Terminal",
    "cheetah-process-viewer": "utilities-system-monitor org.gnome.SystemMonitor",
    "cheetah-disk-usage": "org.gnome.baobab baobab disk-usage-analyzer filelight drive-harddisk",
    "cheetah-help-viewer": "help-browser system-help",
    "cheetah-sherlock": "sherlock catfish system-search",
    "cheetah-stickies": "sticky-notes tomboy gnome-sticky-notes-applet",
    "cheetah-clock": "clock gnome-clocks org.gnome.clocks preferences-system-time",
    "cheetah-expander": "file-roller ark org.gnome.FileRoller",
    "cheetah-preview": "image-viewer eog org.gnome.eog",
    "cheetah-player": "multimedia-video-player quicktime media-player totem org.gnome.Totem multimedia-player",
    "cheetah-photos": "multimedia-photo-manager shotwell org.gnome.Photos photos f-spot photobook",
    "cheetah-camera": "cheese org.gnome.Cheese camera-photo",
    "cheetah-weather": "weather org.gnome.Weather weather-few-clouds",
    "cheetah-characters": "org.gnome.Characters accessories-character-map gucharmap",
    "cheetah-force-quit": "gnome-panel-force-quit",
    "cheetah-compass": "safari com.apple.Safari apple-safari",
    "cheetah-launchpad": "launchpad launcher-program view-app-grid",
    "pref-general": "preferences-system preferences-desktop",
    "pref-access": "preferences-desktop-accessibility",
    "pref-accounts": "system-users",
    "pref-bluetooth": "preferences-system-bluetooth bluetooth blueman",
    "pref-datetime": "preferences-system-time date clock",
    "pref-defaults": "preferences-desktop-default-applications",
    "pref-desktop": "preferences-desktop-wallpaper",
    "pref-displays": "preferences-desktop-display video-display",
    "pref-dock": "dock avant-window-navigator plank",
    "pref-energy": "preferences-system-power energy gnome-power-manager",
    "pref-international": "preferences-desktop-locale",
    "pref-keyboard": "preferences-desktop-keyboard input-keyboard",
    "pref-login": "login-photo preferences-desktop-user",
    "pref-menubar": "gnome-panel panel",
    "pref-mouse": "preferences-desktop-mouse mouse input-mouse",
    "pref-network": "preferences-system-network network-workgroup",
    "pref-notifications": "preferences-system-notifications gnome-panel-notification-area",
    "pref-printers": "printer",
    "pref-screensaver": "preferences-desktop-screensaver",
    "pref-sharing": "preferences-system-sharing folder-remote",
    "pref-shortcuts": "preferences-desktop-keyboard-shortcuts",
    "pref-software": "system-software-update system-software-install",
    "pref-sound": "preferences-desktop-sound multimedia-volume-control audio-card",
    "pref-windows": "preferences-system-windows",
    "dialog-warning-aqua": "dialog-warning",
    "edit-delete-aqua": "user-trash edit-clear",
    "edit-markup": "accessories-text-editor document-edit gtk-edit",
    "changes-prevent-aqua": "dialog-password",
    # the programs Debian adds
    "org.gnome.Logs": "gnome-logs logviewer utilities-log-viewer",
    "org.gnome.DiskUtility": "gnome-disks gnome-disk-utility palimpsest",
    "org.gnome.Nettool": "gnome-nettool",
    "org.gnome.SimpleScan": "simple-scan scanner camera",
    "org.gnome.Chess": "gnome-chess gnome_chess",
    "org.gnome.Contacts": "gnome-contacts contacts x-office-address-book",
    "org.gnome.baobab": "baobab",
    "org.gnome.font-viewer": "gnome-font-viewer fonts",
    "hardinfo2": "hardinfo hwinfo",
    "system-config-printer": "printer",
    "internet-web-browser": "web-browser",
    "internet-mail": "emblem-mail email",
    "libreoffice-main": "libreoffice-startcenter openofficeorg ooo-writer",
    "libreoffice-startcenter": "openofficeorg ooo-writer",
    "libreoffice-writer": "ooo-writer",
    "libreoffice-calc": "ooo-calc",
    "libreoffice-impress": "ooo-impress",
    "libreoffice-draw": "ooo-draw",
    "libreoffice-math": "ooo-math",
    "libreoffice-base": "ooo-base openofficeorg3-base",
    "folder-applications": "folder2 folder",
    "folder-utilities": "folder4 folder",
    "folder-favorites": "user-bookmarks folder-bookmarks folder",
    "folder-drag-accept": "folder-open",
    "folder-home": "user-home",
    "drive-harddisk-system": "drive-harddisk",
    "media-removable": "drive-removable-media",
    "multimedia-audio-player": "audio-player music totem",
    "multimedia-video-player": "video-player totem",
    "multimedia-photo-viewer": "image-viewer eog",
    "preferences-system-power": "gnome-power-manager energy",
    "dialog-question": "gtk-dialog-question",
    "dialog-error": "gtk-dialog-error error",
    "process-stop": "stock_stop gtk-stop",
    "system-search": "search",
    "application-gzip": "application-x-gzip package-x-generic",
    "application-x-xz-compressed-tar": "application-x-compressed-tar package-x-generic",
    "application-vnd.debian.binary-package": "application-x-deb package-x-generic",
    "application-json": "application-javascript text-x-script application-x-javascript text-x-generic",
    "thunderbird-generic": "thunderbird internet-mail emblem-mail email",
    "audio-card": "gnome-sound-properties sound multimedia-volume-control",
    "drive-multidisk": "drive-harddisk",
    "application-x-generic": "unknown application-octet-stream",
    "zoom-in": "gtk-zoom-in stock_zoom-in",
    "zoom-out": "gtk-zoom-out stock_zoom-out",
    "zoom-original": "gtk-zoom-100 stock_zoom-1",
    "list-add": "gtk-add stock_add",
    "media-playback-start": "gtk-media-play-ltr stock_media-play player_play",
    "media-playback-pause": "gtk-media-pause stock_media-pause player_pause",
    "media-playback-stop": "gtk-media-stop stock_media-stop player_stop",
    "media-skip-forward": "gtk-media-next-ltr stock_media-next player_end",
    "media-skip-backward": "gtk-media-previous-ltr stock_media-prev player_start",
    "text-xml": "application-xml text-html",
    "text-csv": "x-office-spreadsheet",
    "text-markdown": "text-x-readme text-x-generic",
    "text-rtf": "application-rtf x-office-document",
}


class Trouble(Exception):
    """Something to tell the user, in a sentence."""


class Cancelled(Exception): pass


def parse(address):
    """An address on GitHub as (owner, name, branch or None, folder within)."""
    text = address.strip()
    if "://" not in text: text = "https://" + text
    wrong = Trouble("Enter the address of a page on GitHub, such as https://github.com/owner/name.")
    try:
        u = urlsplit(text); port = u.port
    except ValueError: raise wrong from None
    if u.scheme.lower() not in ("http", "https") or port or "@" in u.netloc or (u.hostname or "") not in ("github.com", "www.github.com"): raise wrong
    parts = [unquote(p) for p in u.path.split("/") if p]
    if len(parts) < 2: raise wrong
    owner, name, rest = parts[0], re.sub(r"\.git$", "", parts[1]), parts[2:]
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,99}", owner) or not re.fullmatch(r"[\w.-]{1,100}", name, re.A) or name in (".", ".."): raise wrong
    if not rest: return owner, name, None, ""
    if rest[0] != "tree" or len(rest) < 2 or not all(safe(p) for p in rest[1:]): raise wrong
    return owner, name, rest[1], "/".join(rest[2:])


def safe(part):
    """Whether this may be the name of a file or folder."""
    return part not in ("", ".", "..") and len(part.encode("utf-8", "replace")) <= 200 and part.isprintable() and not set(part) & set("/\\,")


class _Redirects(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        check_host(newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def check_host(url):
    u = urlsplit(url)
    if u.scheme != "https" or u.hostname not in HOSTS or u.port not in (None, 443): raise Trouble("GitHub sent the download to another address, so it was stopped.")


def fetch(owner, name, ref, out, progress=lambda n: None, stopped=lambda: False):
    """The repository's files as a tar.gz, written to the open file."""
    url = "https://codeload.github.com/%s/%s/tar.gz/%s" % (quote(owner), quote(name), quote(ref or "HEAD"))
    check_host(url)
    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ssl.create_default_context()), _Redirects())
    opener.addheaders = [("User-Agent", "Cheetah")]
    n = 0
    try:
        with opener.open(url, timeout=20) as r:
            while True:
                if stopped(): raise Cancelled()
                data = r.read(1 << 16)
                if not data: break
                n += len(data)
                if n > MAX_DOWNLOAD: raise Trouble("The download is larger than %d MB, so it was stopped." % (MAX_DOWNLOAD >> 20))
                out.write(data); progress(n)
    except urllib.error.HTTPError as e:
        if e.code == 404: raise Trouble("GitHub has nothing at that address, or it is private.") from None
        raise Trouble("GitHub could not send the theme (error %d). Try again later." % e.code) from None
    except (OSError, http.client.HTTPException) as e:
        raise Trouble("The theme could not be downloaded: %s" % (getattr(e, "reason", None) or e)) from None


def picture(data):
    """(".png" or ".svg", the picture) if this is one of a sensible size, else None. What it is
    called does not count: old sets have SVG drawings and Windows icons that are named .png."""
    if data[:4] == b"\0\0\1\0": data = from_ico(data) or b""
    if data[:8] == b"\x89PNG\r\n\x1a\n":
        if data[12:16] != b"IHDR" or len(data) < 33: return None
        w, h = struct.unpack(">II", data[16:24])
        return (".png", data) if 0 < w <= MAX_PIXELS and 0 < h <= MAX_PIXELS else None
    return (".svg", data) if b"<svg" in data and entities_ok(data) else None


def entities_ok(data):
    """Drawing programs define short names for long addresses. Nothing else may be defined: no
    files, and no names made of other names, which can grow without end."""
    known = re.findall(rb"""<!ENTITY\s+([A-Za-z_][\w.-]{0,40})\s+(?:"([^"&%<]{0,300})"|'([^'&%<]{0,300})')\s*>""", data)
    return len(known) == data.count(b"<!ENTITY") <= 40 and (not known or data.count(b"&") <= 2000)


def from_ico(data):
    """The largest full-colour picture of a Windows icon, as PNG, or None."""
    best = None
    try:
        for k in range(min(struct.unpack_from("<H", data, 4)[0], 64)):
            size, start = struct.unpack_from("<II", data, 6 + 16 * k + 8)
            part = data[start:start + size]
            if part[:8] == b"\x89PNG\r\n\x1a\n": w, h = struct.unpack_from(">II", part, 16)
            else:
                head, w, h, _, bits, packed = struct.unpack_from("<IiiHHI", part)
                h //= 2                                                # the second half is a mask
                if bits != 32 or packed or head != 40 or not (0 < w <= 256 and 0 < h <= 256) or len(part) < 40 + w * h * 4: continue
            if not best or w * h > best[0] * best[1]: best = w, h, part
    except struct.error: return None
    if not best or best[2][:4] == b"\x89PNG": return best and best[2]
    w, h, part = best
    rows = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(part[40 + y * w * 4:40 + (y + 1) * w * 4])
        row[0::4], row[2::4] = row[2::4], row[0::4]                    # blue first there, red first here
        rows += b"\0" + row
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b"")


def unpack(archive, root, stopped=lambda: False):
    """Put the archive's pictures and index.theme files under root, which must be empty.
    Links are made last, and only to things that are there, so no file can be written through one."""
    links, renamed, total, count = {}, {}, 0, 0
    try:
        with tarfile.open(archive, "r|gz") as tar:
            for m in tar:
                if stopped(): raise Cancelled()
                count += 1; total += max(0, m.size)
                if count > MAX_ENTRIES or total > MAX_UNPACKED: raise Trouble("This is too large to be an icon theme.")
                parts = m.name.split("/")[1:]                          # GitHub puts everything in one folder
                if not parts or len(parts) > 12 or not all(safe(p) and not p.startswith(".") for p in parts): continue
                rel = "/".join(parts)
                if m.issym():
                    links[rel] = m.linkname; continue
                index = parts[-1] == "index.theme"
                if not m.isreg() or m.size > (MAX_INDEX if index else MAX_PICTURE) or not (index or rel.endswith((".png", ".svg"))): continue
                data = tar.extractfile(m).read()
                if not index:
                    found = picture(data)
                    if not found: continue
                    ext, data = found
                    if not rel.endswith(ext): renamed[rel] = rel = rel[:-4] + ext
                path = os.path.join(root, rel)
                try:
                    os.makedirs(os.path.dirname(path), exist_ok=True)
                    with open(path, "xb") as f: f.write(data)
                except (FileExistsError, NotADirectoryError): continue  # the archive names something twice
    except (tarfile.TarError, EOFError, ValueError, zlib.error) as e: raise Trouble("The download is damaged. Try again.") from e
    except OSError as e:
        if e.errno is None: raise Trouble("The download is damaged. Try again.") from e
        raise Trouble("The theme could not be saved: %s" % (e.strerror or e)) from e
    made = []
    for rel in links:
        target = follow(rel, links)
        if target in renamed and rel.endswith((".png", ".svg")): target = renamed[target]; rel = rel[:-4] + target[-4:]
        path = os.path.join(root, rel)
        if target is None or any(p in links for p in parents(rel)) or os.path.lexists(path): continue
        if os.path.isfile(os.path.join(root, target)):
            if not rel.endswith((".png", ".svg")) or os.path.splitext(rel)[1] != os.path.splitext(target)[1]: continue
        elif not os.path.isdir(os.path.join(root, target)) or (rel + "/").startswith(target + "/"): continue
        made.append((path, os.path.relpath(os.path.join(root, target), os.path.dirname(path))))
    for path, target in made:
        try:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            os.symlink(target, path)
        except OSError: continue


def parents(rel):
    while "/" in rel:
        rel = rel.rsplit("/", 1)[0]
        yield rel


def follow(rel, links):
    """Where a link of the archive ends, as a path in it, or None if it leaves it or goes round."""
    for _ in range(20):
        hit = rel if rel in links else next((p for p in parents(rel) if p in links), None)
        if hit is None: return rel
        to = links[hit]
        if to.startswith("/") or "\0" in to: return None
        rel = posixpath.normpath(posixpath.join(posixpath.dirname(hit), to) + rel[len(hit):])
        if rel == "." or rel.split("/")[0] == "..": return None
    return None


# ---- making themes of it ---------------------------------------------------------

def read_index(path):
    """(name, [(folder, values)], inherited themes) of an index.theme, or None if it is not an icon theme."""
    k = GLib.KeyFile()
    try:
        with open(path, encoding="utf-8", errors="replace") as f: text = f.read()
        k.load_from_data(text, len(text.encode()), GLib.KeyFileFlags.NONE)
    except (OSError, GLib.Error): return None

    def get(group, key):
        try: return k.get_string(group, key).strip()
        except GLib.Error: return ""

    def number(group, key):
        v = get(group, key)
        return int(v) if re.fullmatch(r"[0-9]{1,4}", v) and int(v) else None
    if not get("Icon Theme", "Directories"): return None
    top, dirs, seen = os.path.dirname(path), [], set()
    for d in (get("Icon Theme", "Directories") + "," + get("Icon Theme", "ScaledDirectories")).split(","):
        d = d.strip().rstrip("/")
        size = number(d, "Size") if d else None
        if d in seen or not size or not all(safe(p) for p in d.split("/")) or not re.fullmatch(r"[^\[\]]+", d) or not os.path.isdir(os.path.join(top, d)): continue
        seen.add(d)
        v = {"Size": size, "Type": get(d, "Type") if get(d, "Type") in ("Fixed", "Scalable", "Threshold") else "Threshold"}
        for key in ("MinSize", "MaxSize", "Threshold", "Scale"):
            if number(d, key): v[key] = number(d, key)
        if CONTEXTS.fullmatch(get(d, "Context")): v["Context"] = get(d, "Context")
        dirs.append((d, v))
    for d in sorted(glob.glob("*/*", root_dir=top)):                   # folders of a plain size that were forgotten
        m = re.fullmatch(r"([1-9]\d{1,2})x\1/([a-z]+)", d)
        if m and d not in seen and m[2] in FOLDERS and os.path.isdir(os.path.join(top, d)): dirs.append((d, {"Size": int(m[1]), "Type": "Fixed", "Context": FOLDERS[m[2]]}))
    name = "".join(c for c in get("Icon Theme", "Name") if c.isprintable())[:60].strip()
    return (name, dirs, [x.strip() for x in get("Icon Theme", "Inherits").split(",") if x.strip()]) if dirs else None


def arrange(dirs):
    """Small drawings first. A set of plain bitmaps would otherwise be shown at the nearest size
    it has, enlarged and blurred, so its big drawings are declared to suit every other size."""
    if not any(v["Type"] == "Scalable" for _, v in dirs):
        for _, v in dirs:
            if v["Size"] >= 96 and v.get("Scale", 1) == 1: v.update(Type="Scalable", MinSize=8, MaxSize=512)
    # of several that suit any size, GTK takes the first: let that be the most detailed
    return sorted(dirs, key=lambda x: (1, -x[1]["Size"], x[0]) if x[1]["Type"] == "Scalable" else (0, x[1]["Size"], x[0]))


def width(path):
    with open(path, "rb") as f: head = f.read(24)
    return struct.unpack(">I", head[16:20])[0]


def drop_stretched(top, dirs):
    """Small bitmaps in a folder that claims to suit every size would be stretched."""
    for d, v in dirs:
        if v["Type"] != "Scalable" or os.path.islink(os.path.join(top, d)): continue
        paths = [os.path.join(top, d, f) for f in os.listdir(os.path.join(top, d)) if f.endswith(".png")]
        for p in [p for p in paths if os.path.isfile(p) and width(p) < 32]: os.unlink(p)


def drawings(top, dirs):
    """{name: its largest picture}, with how large that is."""
    out = {}
    for d, v in dirs:
        for f in sorted(os.listdir(os.path.join(top, d))):
            stem, ext = os.path.splitext(f)
            path = os.path.join(top, d, f)
            if ext not in (".png", ".svg") or not os.path.isfile(path): continue
            size = v["Size"] if v["Type"] != "Scalable" else 128 if ext == ".svg" else width(path)
            if stem not in out or size > out[stem][1]: out[stem] = path, size
    return out


def grey(path):
    try: pb = GdkPixbuf.Pixbuf.new_from_file_at_size(path, 16, 16)
    except GLib.Error: return False
    n, row, px = pb.get_n_channels(), pb.get_rowstride(), pb.get_pixels()
    for y in range(pb.get_height()):
        for x in range(pb.get_width()):
            i = y * row + x * n
            if (n < 4 or px[i + 3] > 60) and max(px[i:i + 3]) - min(px[i:i + 3]) > 24: return False
    return True


def drop_grey(top, dirs, big):
    """Some sets draw places in grey at the smallest size only. They look out of place beside the
    coloured ones and vanish on a selected row, so the larger drawing is scaled down instead.
    Returns the names that were only links to those, with what they led to."""
    lost = {}
    for d, v in dirs:
        if v["Size"] > 16 or v["Type"] == "Scalable" or v.get("Context") != "Places" or os.path.islink(os.path.join(top, d)): continue
        folder = os.path.join(top, d)
        doomed = [f for f in os.listdir(folder) if "-symbolic" not in f and big.get(os.path.splitext(f)[0], ("", 0))[1] >= 32
                  and grey(os.path.join(folder, f)) and not grey(big[os.path.splitext(f)[0]][0])]
        gone = {os.path.splitext(f)[0] for f in doomed}
        for f in os.listdir(folder):
            stem, to = os.path.splitext(f)[0], os.path.splitext(os.path.basename(os.path.realpath(os.path.join(folder, f))))[0]
            if to in gone and stem not in gone and "-symbolic" not in f and big[stem][1] < 32: lost[stem] = to
        for f in doomed: os.unlink(os.path.join(folder, f))
    return lost


def drop_undeclared(themes):
    """GTK also looks in folders that index.theme does not list, so what is in them goes away.
    themes: [(folder of the theme, its dirs)]"""
    listed = {os.path.realpath(os.path.join(top, d)) for top, dirs in themes for d, _ in dirs}
    for folder in listed:
        for f in os.listdir(folder):
            p = os.path.join(folder, f); real = os.path.realpath(p)
            if os.path.islink(p) and os.path.isfile(real) and os.path.dirname(real) not in listed: os.unlink(p); os.link(real, p)
    for top, _ in themes:
        for d, _, names in os.walk(top, topdown=False):
            if d in listed: continue
            for f in names: os.unlink(os.path.join(d, f))
            if not os.listdir(d): os.rmdir(d)


def own_folder():
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data")
    return next((os.path.realpath(p) for p in (os.path.join(d, "icons", "Cheetah") for d in [here] + GLib.get_system_data_dirs()) if os.path.isdir(p)), None)


def own_names():
    """What Cheetah draws itself: {name: the other names of the same drawing}."""
    top = own_folder()
    drawn = {}
    for d, _, names in os.walk(top or os.devnull):
        for f in names:
            if not f.endswith(".svg"): continue
            with open(os.path.join(d, f), "rb") as h: drawn.setdefault(h.read(), []).append((os.path.basename(d), f[:-4]))
    # those of the same kind come first: a program before a kind of file that looks like it
    return {n: [m for c, m in sorted(same, key=lambda x: (x[0] != kind, x)) if m != n] for same in drawn.values() for kind, n in same}


def drop_tiny(top, dirs, own):
    """What a theme has only at a tiny size would be shown enlarged; Cheetah's own drawing is better.
    The menu bar's icons and those of buttons are meant to be small."""
    dirs = [(d, v) for d, v in dirs if v.get("Context") in ("Places", "Devices", "MimeTypes", "Applications")]
    big = drawings(top, dirs)
    tiny = {n for n, (_, size) in big.items() if size < 32} & set(own)
    # GTK would take the flat variant of a theme before the full drawing of the next one
    tiny |= {n for n in big if n.endswith("-symbolic") and n[:-9] in own and (n[:-9] in tiny or n[:-9] not in big)}
    for d, _ in dirs:
        if os.path.islink(os.path.join(top, d)): continue
        for f in os.listdir(os.path.join(top, d)):
            if os.path.splitext(f)[0] in tiny: os.unlink(os.path.join(top, d, f))


def add_names(top, big, own, lost):
    """Give the names Cheetah uses to the theme's fitting drawings. True if there were any.
    A name without a drawing of its own shares that of a name which means the same to Cheetah."""
    lower = {}
    for n in sorted(big): lower.setdefault(n.casefold(), n)
    folder = os.path.join(top, "cheetah-names")
    shutil.rmtree(folder, ignore_errors=True)
    for name in sorted({*ALIASES, *own, *lost}):
        if name in big: continue
        others = ALIASES.get(name, "").split() + ([lost[name]] if name in lost else [])
        for same in own.get(name, ()): others += [same] + ALIASES.get(same, "").split()
        source = next((big[lower[o.casefold()]] for o in others if o.casefold() in lower and big[lower[o.casefold()]][1] >= 32), None)
        if not source: continue
        os.makedirs(folder, exist_ok=True)
        os.symlink(os.path.relpath(os.path.realpath(source[0]), os.path.realpath(folder)), os.path.join(folder, name + os.path.splitext(source[0])[1]))
    return os.path.isdir(folder)


NAMED = ("cheetah-names", {"Size": 128, "MinSize": 8, "MaxSize": 512, "Type": "Scalable", "Context": "Applications"})
# This one comes last: the theme may have a drawing of the browser's own, such as Firefox's, and of
# folders that suit a size equally well GTK 3 takes the last.
BROWSER = ("cheetah-browser", dict(NAMED[1]))
MAC = re.compile(r"mac[ ._-]?os|os[ ._-]?x(?![a-z])|white-?sur", re.I)


def layout(ident, title, dirs, named):
    """The folders for index.theme, with those Cheetah adds."""
    return dirs + ([NAMED] if named else []) + ([BROWSER] if MAC.search(ident + " " + title) else [])


def browser():
    """On a Mac the web is behind a compass, so in sets of Mac icons the default web browser gets the
    theme's Safari icon, or else Cheetah's compass. It is done with links under the names of the
    browser's icon, which every program finds."""
    app = Gio.AppInfo.get_default_for_type("x-scheme-handler/https", False)
    icon = app.get_icon() if app else None
    names = {n for n in icon.get_names() if safe(n) and not n.endswith("-symbolic")} if isinstance(icon, Gio.ThemedIcon) else set()
    icons, own = homes()[1], own_folder()
    for ident in sorted(os.listdir(icons)) if os.path.isdir(icons) else ():
        if not store_of(ident): continue
        top = os.path.realpath(os.path.join(icons, ident)); folder = os.path.join(top, BROWSER[0])
        found = read_index(os.path.join(top, "index.theme"))
        if not found or not MAC.search(ident + " " + found[0]): continue
        art = drawings(top, [x for x in found[1] if x[0] != BROWSER[0]]).get("cheetah-compass", (None,))[0]
        art = os.path.realpath(art) if art else own and os.path.join(own, "scalable", "apps", "cheetah-compass.svg")
        want = {n + os.path.splitext(art)[1]: art for n in names} if art and os.path.isfile(art) else {}
        try:
            if want == {f: os.readlink(os.path.join(folder, f)) for f in (os.listdir(folder) if os.path.isdir(folder) else ())}: continue
            # made aside and put in place at once: every program of Cheetah may be doing this at the same time
            new = tempfile.mkdtemp(prefix=".browser-", dir=top); os.chmod(new, 0o755)
            try:
                for f, to in want.items(): os.symlink(to, os.path.join(new, f))
                shutil.rmtree(folder, ignore_errors=True); os.rename(new, folder)
            finally: shutil.rmtree(new, ignore_errors=True)
        except OSError: continue                                       # another one was faster, or it stays as it was


def stamp(own):
    """Changes whenever Cheetah asks for other names than before."""
    return hashlib.sha256(repr((sorted(ALIASES.items()), sorted(own.items()))).encode()).hexdigest()[:16]


def write_index(top, title, dirs, inherits, names):
    path = os.path.join(top, "index.theme")
    with open(path + ".new", "w", encoding="utf-8") as f:
        f.write("[Icon Theme]\nName=%s\nInherits=%s\nExample=folder\nX-Cheetah-Names=%s\nDirectories=%s\n" % (title.replace("\\", "\\\\"), ",".join(inherits), names, ",".join(d for d, _ in dirs)))
        for d, v in dirs: f.write("\n[%s]\n%s" % (d, "".join("%s=%s\n" % x for x in v.items())))
    os.replace(path + ".new", path)


def refresh():
    """Give the themes fetched earlier the names that a newer Cheetah uses, such as those of its new
    programs. It works on what is there already, without the network."""
    icons, own, now = homes()[1], None, None
    for ident in sorted(os.listdir(icons)) if os.path.isdir(icons) else ():
        if not store_of(ident): continue
        top = os.path.realpath(os.path.join(icons, ident)); index = os.path.join(top, "index.theme")
        if own is None: own = own_names(); now = stamp(own)
        try:
            with open(index, encoding="utf-8") as f:
                if "X-Cheetah-Names=%s\n" % now in f.read(): continue
            found = read_index(index)
            if not found: continue
            title, dirs, inherits = found
            dirs = [x for x in dirs if x[0] not in (NAMED[0], BROWSER[0])]
            big, folder = drawings(top, dirs), os.path.join(top, NAMED[0])
            # names of the theme's own that led to a drawing which was dropped; only these links still know where to
            lost = {}
            for f in os.listdir(folder) if os.path.isdir(folder) else ():
                stem, to = os.path.splitext(f)[0], os.path.splitext(os.path.basename(os.path.realpath(os.path.join(folder, f))))[0]
                if stem not in ALIASES and stem not in own and to in big: lost[stem] = to
            write_index(top, title, layout(ident, title, dirs, add_names(top, big, own, lost)), inherits, now)
        except OSError: continue                                       # it goes on as it was
    browser()


def find_themes(root):
    """The folders that hold an icon theme, the outermost first."""
    out = []
    for d, sub, names in os.walk(root):
        if "index.theme" in names:
            found = read_index(os.path.join(d, "index.theme"))
            if found: out.append((os.path.relpath(d, root).replace(os.sep, "/"), found)); sub[:] = []
    return sorted(out, key=lambda x: (x[0].count("/"), x[0].casefold()))


def homes():
    data = GLib.get_user_data_dir()
    return os.path.join(data, "cheetah", "icon-themes"), os.path.join(data, "icons")


def store_name(owner, name): return (owner + "." + name).lower()


def theme_id(store, folder): return PREFIX + store + ("" if folder == "." else "." + re.sub(r"[^\w.-]", "-", folder.replace("/", ".")))


def build(root, store, name):
    """Turn unpacked files into themes: [(folder, id)]."""
    found = find_themes(root)[:MAX_THEMES]
    if not found: raise Trouble("There is no icon theme at that address. An icon theme has a file called index.theme.")
    ids = {folder: theme_id(store, folder) for folder, _ in found}
    if len(set(ids.values())) < len(ids): raise Trouble("The themes at that address have names that cannot be told apart.")
    beside = {posixpath.basename(folder): i for folder, i in ids.items()}
    root = os.path.realpath(root)
    drop_undeclared([(os.path.normpath(os.path.join(root, folder)), dirs) for folder, (_, dirs, _) in found])
    ready, own = [], own_names()
    for folder, (title, dirs, inherits) in found:
        top = os.path.normpath(os.path.join(root, folder))
        dirs = arrange(dirs)
        drop_stretched(top, dirs)
        lost = drop_grey(top, dirs, drawings(top, dirs))
        drop_tiny(top, dirs, own)
        ready.append((folder, top, title, dirs, inherits, lost))
    for d, _, names in os.walk(root):                                  # links to what is gone
        for f in names:
            if not os.path.exists(os.path.join(d, f)): os.unlink(os.path.join(d, f))
    for folder, top, title, dirs, inherits, lost in ready:                   # once nothing more goes away
        dirs = layout(ids[folder], title or name, dirs, add_names(top, drawings(top, dirs), own, lost))
        write_index(top, title or name, dirs, [beside[x] for x in inherits if x in beside and beside[x] != ids[folder]] + ["Cheetah", "Adwaita", "gnome", "hicolor"], stamp(own))
    return [(folder, ids[folder]) for folder, *_ in ready]


def install(address, progress=lambda n: None, stopped=lambda: False):
    """Fetch the themes at an address and return the id of the one to use."""
    owner, name, ref, folder = parse(address)
    stores, icons = homes()
    store = store_name(owner, name)
    try:
        os.makedirs(stores, exist_ok=True); os.makedirs(icons, exist_ok=True)
        sweep(stores)
        with tempfile.TemporaryDirectory(prefix=".new-", dir=stores) as tmp:
            with open(os.path.join(tmp, "archive"), "w+b") as f:
                fetch(owner, name, ref, f, progress, stopped)
            progress(None)                                             # all here; what follows can take a while too
            root = os.path.join(tmp, "files"); os.mkdir(root)
            unpack(os.path.join(tmp, "archive"), root, stopped)
            made = build(root, store, name)
            use = next((i for f, i in made if f == folder), None) if folder else made[0][1]
            if not use: raise Trouble("There is no icon theme in the folder “%s”." % folder)
            if stopped(): raise Cancelled()
            final = os.path.join(stores, store)
            unlink(store)
            if os.path.isdir(final): os.rename(final, os.path.join(tmp, "old"))
            os.rename(root, final)
            for f, i in made: os.symlink(os.path.normpath(os.path.join(final, f)), os.path.join(icons, i))
    except OSError as e: raise Trouble("The theme could not be saved: %s" % (e.strerror or e)) from e
    browser()
    return use


def sweep(stores):
    """Clear away what an interrupted download left behind."""
    for f in os.listdir(stores):
        p = os.path.join(stores, f)
        if f.startswith(".new-") and time.time() - os.lstat(p).st_mtime > 86400: shutil.rmtree(p, ignore_errors=True)


def links_of(store):
    """The links in the icons folder that lead into a store."""
    stores, icons = homes()
    base, out = os.path.join(stores, store), []
    for f in os.listdir(icons) if os.path.isdir(icons) else ():
        p = os.path.join(icons, f)
        if f.startswith(PREFIX) and os.path.islink(p) and (os.readlink(p) + "/").startswith(base + "/"): out.append(p)
    return out


def installed(store):
    """The ids of the themes a store holds."""
    return [os.path.basename(p) for p in links_of(store)]


def unlink(store):
    for p in links_of(store): os.unlink(p)


def store_of(ident):
    """The store an installed theme belongs to, or None if it did not come from GitHub."""
    stores, icons = homes()
    p = os.path.join(icons, ident)
    if not ident.startswith(PREFIX) or not os.path.islink(p): return None
    rel = os.path.relpath(os.readlink(p), stores).split(os.sep)[0]
    return rel if rel not in ("", ".", "..") else None


def remove(ident):
    """Remove a fetched theme, and the others that came with it."""
    store = store_of(ident)
    if not store: return
    unlink(store)
    shutil.rmtree(os.path.join(homes()[0], store), ignore_errors=True)


class Fetch:
    """install() in the background. told(text) says how far it is, and done(id, trouble) ends it, both
    on the main loop; after stop(), done gets neither."""

    def __init__(self, address, told, done):
        self.told, self.done, self.stopped, self.shown = told, done, threading.Event(), 0
        told("Connecting to GitHub…")
        threading.Thread(target=self.work, args=(address,), daemon=True).start()

    def stop(self): self.stopped.set()

    def progress(self, n):
        if n is not None and n - self.shown < 500000: return
        self.shown = n
        text = "Preparing the icons…" if n is None else "Downloading: %.1f MB" % (n / 1e6)
        GLib.idle_add(lambda: not self.stopped.is_set() and self.told(text) and False)

    def work(self, address):
        ident = trouble = None
        try: ident = install(address, self.progress, self.stopped.is_set)
        except Cancelled: pass
        except Trouble as e: trouble = str(e)
        except Exception as e: trouble = "Something unexpected happened: %s" % e
        GLib.idle_add(lambda: self.done(ident, trouble) and False)
