"""Debian's programs under the names a Mac of 2001 gave the same tools, in Cheetah sessions only.

The session puts a folder of its own in front of XDG_DATA_DIRS and copies the
launchers of these programs there with another Name. Nothing in /usr changes,
other desktops still show the usual names, and a copy whose program was
removed goes away the next time the list of programs changes."""
import os

from gi.repository import GLib

# desktop id: Mac-style name. The icons are drawn by Cheetah's icon theme under the programs' own icon names.
RENAME = {
    "org.gnome.DiskUtility.desktop": "Disk Utility",
    "org.gnome.Logs.desktop": "Console",
    "hardinfo2.desktop": "System Profiler",
    "org.gnome.Nettool.desktop": "Network Utility", "gnome-nettool.desktop": "Network Utility",
    "system-config-printer.desktop": "Print Center",
    "org.gnome.SimpleScan.desktop": "Image Capture", "simple-scan.desktop": "Image Capture",
    "org.gnome.Chess.desktop": "Chess", "gnome-chess.desktop": "Chess",
    "org.gnome.Contacts.desktop": "Address Book",
    "org.gnome.font-viewer.desktop": "Font Viewer",
    "org.gnome.Characters.desktop": "Character Palette",
    "org.gnome.baobab.desktop": "Disk Usage",
}
MARK = "X-Cheetah-Renamed"


def folder():
    """The data folder that goes in front of XDG_DATA_DIRS."""
    return os.path.join(os.environ.get("XDG_RUNTIME_DIR") or GLib.get_user_cache_dir(), "cheetah-names")


def originals(dirs):
    """{desktop id: path} for the programs to rename, from the system's folders (first one wins)."""
    out = {}
    for d in dirs:
        for k in RENAME:
            p = os.path.join(d, "applications", k)
            if k not in out and os.path.isfile(p): out[k] = p
    return out


def refresh(dirs=None):
    """Write the renamed copies; remove those whose program is gone. Returns True if anything changed."""
    mine = folder()
    dirs = [d for d in (dirs or os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share").split(":")) if d and os.path.normpath(d) != os.path.normpath(mine)]
    apps = os.path.join(mine, "applications")
    try: os.makedirs(apps, mode=0o700, exist_ok=True)
    except OSError: return False
    found, changed = originals(dirs), False
    for k, src in found.items():
        kf = GLib.KeyFile()
        try: kf.load_from_file(src, GLib.KeyFileFlags.KEEP_COMMENTS | GLib.KeyFileFlags.KEEP_TRANSLATIONS)
        except GLib.Error: continue
        g = "Desktop Entry"
        if not kf.has_group(g): continue
        try: old = kf.get_string(g, "Name")
        except GLib.Error: old = ""
        for key in kf.get_keys(g)[0]:
            if key.startswith("Name[") or key.startswith("X-GNOME-FullName"): kf.remove_key(g, key)
        kf.set_string(g, "Name", RENAME[k]); kf.set_string(g, MARK, old)
        text = kf.to_data()[0]
        dst = os.path.join(apps, k)
        try:
            with open(dst) as f:
                if f.read() == text: continue
        except OSError: pass
        tmp = dst + ".new"
        with open(tmp, "w") as f: f.write(text)
        os.replace(tmp, dst); changed = True
    for n in os.listdir(apps):
        if n.endswith(".desktop") and n not in found:
            try: os.unlink(os.path.join(apps, n)); changed = True
            except OSError: pass
    return changed
