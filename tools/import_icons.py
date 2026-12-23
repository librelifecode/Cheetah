#!/usr/bin/env python3
"""Builds data/icons/Cheetah from a checkout of the Mac-OS-X-Cheetah icon theme
(https://github.com/B00merang-Artwork/Mac-OS-X-Cheetah):

    python3 tools/import_icons.py /path/to/Mac-OS-X-Cheetah

Cheetah's own icon names become links to icons of that set. The few names it has
nothing for are still drawn by gen_icons.py."""
import os, shutil, subprocess, sys, tempfile

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "icons", "Cheetah")
CONTEXT = dict(actions="Actions", apps="Applications", categories="Categories", devices="Devices", emblems="Emblems",
               mimetypes="MimeTypes", notifications="Status", places="Places", status="Status")

# the set's icon: the names it also answers to
ALIASES = {
    "distributor-logo": "cheetah",
    "system-file-manager": "cheetah-finder",
    "preferences-system": "cheetah-preferences pref-general",
    "accessories-calculator": "cheetah-calculator",
    "accessories-text-editor": "cheetah-textedit",
    "accessories-character-map": "cheetah-keycaps gnome-characters org.gnome.Characters",
    "applets-screenshooter": "cheetah-grab org.xfce.screenshooter",
    "calendar": "cheetah-calendar org.gnome.Calendar",
    "accessories-dictionary": "cheetah-dictionary org.xfce.Dictionary",
    "utilities-terminal": "cheetah-terminal cheetah-console org.xfce.terminal",
    "utilities-system-monitor": "cheetah-process-viewer org.xfce.taskmanager",
    "help-browser": "cheetah-help-viewer yelp org.gnome.Yelp",
    "Sherlock": "cheetah-sherlock org.xfce.catfish",
    "tomboy": "cheetah-stickies sticky-notes",
    "clock": "cheetah-clock org.gnome.clocks",
    "file-roller": "cheetah-expander org.gnome.FileRoller",
    "image-viewer": "cheetah-preview org.xfce.ristretto",
    "quicktime": "cheetah-player multimedia-video-player org.xfce.parole",
    "contacts": "cheetah-address-book gnome-contacts org.gnome.Contacts x-office-address-book",
    "gnome_chess": "cheetah-chess gnome-chess org.gnome.Chess",
    "baobab": "cheetah-disk-usage org.gnome.baobab",
    "palimpsest": "cheetah-disk-utility gnome-disks org.gnome.DiskUtility",
    "gnome-panel-force-quit": "cheetah-force-quit",
    "launcher-program": "cheetah-launchpad org.cheetah.Launchpad",
    "camera": "cheetah-image-capture simple-scan org.gnome.SimpleScan",
    "gnome-nettool": "cheetah-network-utility org.gnome.Nettool",
    "hwinfo": "cheetah-system-profiler hardinfo hardinfo2",
    "computer": "cheetah-about",
    "preferences-desktop-accessibility": "pref-access accessibility",
    "system-users": "pref-accounts",
    "bluetooth": "pref-bluetooth blueman preferences-system-bluetooth",
    "date": "pref-datetime",
    "preferences-desktop-default-applications": "pref-defaults",
    "preferences-desktop-wallpaper": "pref-desktop",
    "preferences-desktop-display": "pref-displays",
    "avant-window-navigator": "pref-dock",
    "energy": "pref-energy",
    "preferences-desktop-locale": "pref-international preferences-desktop-language",
    "preferences-desktop-keyboard": "pref-keyboard",
    "login-photo": "pref-login",
    "panel": "pref-menubar",
    "mouse": "pref-mouse",
    "preferences-system-network": "pref-network",
    "gnome-panel-notification-area": "pref-notifications notification-area preferences-system-notifications",
    "printer": "pref-printers",
    "preferences-desktop-screensaver": "pref-screensaver",
    "shares": "pref-sharing preferences-system-sharing",
    "preferences-desktop-keyboard-shortcuts": "pref-shortcuts",
    "system-software-update": "pref-software system-software-install",
    "preferences-desktop-sound": "pref-sound",
    "preferences-system-windows": "pref-windows",
    "web-browser": "internet-web-browser",
    "email": "internet-mail emblem-mail",
    "application-default-icon": "application-x-executable",
    "folder-open": "folder-drag-accept",
    "package-x-generic": "application-vnd.debian.binary-package application-x-deb",
    "dialog-warning": "dialog-warning-aqua",
    "edit-clear": "edit-delete-aqua",
    "search": "system-search",
    "stock_stop": "process-stop",
    "application-x-gzip": "application-gzip",
    "application-x-compressed-tar": "application-x-xz-compressed-tar",
    "application-x-javascript": "application-json",
    "gtk-dialog-question": "dialog-question",
    "folder2": "folder-applications",
    "folder4": "folder-utilities",
    "user-bookmarks": "folder-favorites",
    "ooo-writer": "libreoffice-writer libreoffice-main",
    "ooo-calc": "libreoffice-calc",
    "ooo-impress": "libreoffice-impress",
    "drive-removable-media": "media-removable",
    "music": "multimedia-audio-player",
    "eog": "multimedia-photo-viewer",
    "text-editor": "org.xfce.mousepad",
    "input-mouse": "preferences-desktop-mouse",
    "user-info": "preferences-desktop-user",
    "gnome-panel-clock": "preferences-system-time",
    "gnome-power-manager": "preferences-system-power xfce4-power-manager-settings",
    "access": "preferences-universal-access",
    "gtk-print": "system-config-printer",
    "thunderbird": "thunderbird-generic",
    "logviewer": "utilities-log-viewer gnome-logs org.gnome.Logs",
    "fonts": "gnome-font-viewer org.gnome.font-viewer",
    "gnome-help": "help-contents",
    "zoom-best-fit": "zoom-fit-best",
    "spreadsheet": "text-csv",
    "text-x-readme": "text-markdown",
    "application-rtf": "text-rtf",
    "user-home": "folder-home",
    "drive-harddisk": "drive-harddisk-system",
}

# 16 pixel places the set only draws in grey, as later sidebars had them. They look out of
# place beside its blue folders and vanish on a selected row, so the colour drawings are scaled down instead.
GREY = """deja-dup document-open-recent drive-cdrom drive-harddisk drive-optical drive-removable-media-usb folder-dropbox
    folder-remote gnome-dev-cdrom gtk-cdrom media-cdrom media-optical network-workgroup user-desktop user-home user-trash
    user-trash-full""".split()


def stem(f): return os.path.splitext(f)[0]


def files(root):
    for d, _, names in os.walk(root):
        for n in sorted(names):
            if n.endswith((".png", ".svg")): yield os.path.join(d, n)


def best(name):
    """The set's largest drawing of a name."""
    found = [f for f in files(OUT) if stem(os.path.basename(f)) == name and os.path.exists(f)]
    order = ["128x128", "48x48", "64x64", "32x32", "24x24", "22x22", "16x16"]
    return min(found, key=lambda f: order.index(os.path.relpath(f, OUT).split(os.sep)[0])) if found else None


def drop_grey():
    small, links = os.path.join(OUT, "16x16", "places"), []
    for f in list(files(small)):
        if os.path.islink(f) and stem(os.path.basename(os.path.realpath(f))) in GREY: links.append((f, stem(os.path.basename(os.path.realpath(f)))))
    for f, _ in links: os.unlink(f)
    for n in GREY:
        f = os.path.join(small, n + ".png")
        if os.path.exists(f): os.unlink(f)
        if not best(n): sys.exit("the set has no colour icon called " + n)
    for f, n in links:                                         # names that were only links to a grey one
        name = stem(os.path.basename(f))
        if name.endswith("-symbolic") or best(name): continue
        big = os.path.join(OUT, "128x128", "places", n + ".png")
        if not os.path.exists(big): big = best(n)
        os.symlink(os.path.basename(big), os.path.join(os.path.dirname(big), name + os.path.splitext(big)[1]))


def main(src):
    shutil.rmtree(OUT, ignore_errors=True)
    shutil.copytree(src, OUT, symlinks=True, ignore=shutil.ignore_patterns(".git", "README*", "index.theme"))
    for f in list(files(OUT)):
        if not os.path.exists(f): os.unlink(f)                 # links that lead nowhere upstream
    # upstream's "scalable" folder holds 16 pixel copies, which would be stretched
    shutil.rmtree(os.path.join(OUT, "scalable"), ignore_errors=True)
    for f in list(files(OUT)):
        if not os.path.exists(f): os.unlink(f)
    drop_grey()
    # choose every source before anything is replaced, keeping the art itself
    chosen = {}
    for source, names in ALIASES.items():
        f = best(source)
        if not f: sys.exit("the set has no icon called " + source)
        for n in names.split(): chosen[n] = os.path.realpath(f)
    keep = set(chosen.values())
    for f in list(files(OUT)):
        if stem(os.path.basename(f)) in chosen and os.path.realpath(f) not in keep: os.unlink(f)
    for name, target in sorted(chosen.items()):
        if best(name): continue
        context = os.path.basename(os.path.dirname(target))
        link = os.path.join(OUT, "128x128", context, name + os.path.splitext(target)[1])
        os.makedirs(os.path.dirname(link), exist_ok=True)
        os.symlink(os.path.relpath(target, os.path.dirname(os.path.realpath(link))), link)
    for f in list(files(OUT)):
        if not os.path.exists(f): os.unlink(f)

    have, drawn = {stem(os.path.basename(f)) for f in files(OUT)}, []
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), "gen_icons.py"), tmp], check=True, stdout=subprocess.DEVNULL)
        for f in files(tmp):
            if stem(os.path.basename(f)) in have: continue
            to = os.path.join(OUT, "fallback", os.path.basename(os.path.dirname(f)))
            os.makedirs(to, exist_ok=True)
            shutil.copy(f, to); drawn.append(stem(os.path.basename(f)))

    dirs = sorted({os.path.relpath(os.path.dirname(f), OUT) for f in files(OUT)},
                  key=lambda d: (d.startswith(("fallback",)), int(d.split("x")[0]) if d[0].isdigit() else 0, d))
    with open(os.path.join(OUT, "index.theme"), "w") as t:
        t.write("[Icon Theme]\nName=Cheetah\nComment=Mac-OS-X-Cheetah icons for the Cheetah desktop\n"
                "Inherits=Adwaita,gnome,hicolor\nExample=folder\nDirectories=%s\n" % ",".join(dirs))
        for d in dirs:
            size, context = d.split("/")
            t.write("\n[%s]\nContext=%s\n" % (d, CONTEXT[context]))
            # the big drawings are scaled to whatever is asked for
            if size in ("128x128", "fallback"): t.write("Size=128\nMinSize=8\nMaxSize=512\nType=Scalable\n")
            else: t.write("Size=%s\nType=Fixed\n" % size.split("x")[0])
    print("drawn here, the set has none:", " ".join(sorted(drawn)))


if __name__ == "__main__":
    if len(sys.argv) != 2: sys.exit(__doc__)
    main(sys.argv[1])
