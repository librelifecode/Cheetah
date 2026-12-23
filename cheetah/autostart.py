"""Programs that open at login: the XDG autostart folders. No GTK here; the session uses it too."""
import os
import shutil

from gi.repository import Gio, GLib

DESKTOP = "Cheetah"
# Cheetah does these jobs itself; a second one would only get in the way
ALREADY = ("polkit-mate-authentication-agent", "polkit-gnome-authentication-agent", "polkit-kde-authentication-agent", "lxpolkit", "lxqt-policykit-agent", "light-locker", "xscreensaver", "mate-screensaver", "cinnamon-screensaver", "xfce4-screensaver", "xfce4-notifyd", "notification-daemon", "dunst")


def user_dir(): return os.path.join(GLib.get_user_config_dir(), "autostart")
def folders(): return [user_dir()] + [os.path.join(d, "autostart") for d in GLib.get_system_config_dirs()]


class Entry:
    def __init__(self, path):
        self.path, self.id = path, os.path.basename(path)
        k = GLib.KeyFile(); k.load_from_file(path, GLib.KeyFileFlags.NONE)
        G = "Desktop Entry"

        def get(n, d=""):
            try: return k.get_string(G, n)
            except GLib.Error: return d

        def lst(n): return [x for x in get(n).split(";") if x]
        try: self.name = k.get_locale_string(G, "Name", None)
        except GLib.Error: self.name = self.id
        try: self.comment = k.get_locale_string(G, "Comment", None)
        except GLib.Error: self.comment = ""
        self.command, self.dir, i = get("Exec"), get("Path"), get("Icon")
        self.icon = Gio.FileIcon.new(Gio.File.new_for_path(i)) if i.startswith("/") else Gio.ThemedIcon.new_from_names([i, "application-x-executable"] if i else ["application-x-executable"])
        self.hidden = get("Hidden").lower() == "true" or get("X-GNOME-Autostart-enabled").lower() == "false"
        only, never = lst("OnlyShowIn"), lst("NotShowIn")
        t = get("TryExec")
        self.ours = (not only or DESKTOP in only) and DESKTOP not in never and bool(self.command) and get("Type", "Application") == "Application" and (not t or shutil.which(t) is not None)
        self.delay = int(get("X-GNOME-Autostart-Delay", "0") or 0) if get("X-GNOME-Autostart-Delay", "0").isdigit() else 0
        self.on = self.ours and not self.hidden


def entries():
    """Everything that could open at login here; a file of your own hides the system's of the same name."""
    seen, out = set(), []
    for d in folders():
        try: names = sorted(os.listdir(d))
        except OSError: continue
        for n in names:
            if not n.endswith(".desktop") or n in seen: continue
            seen.add(n)
            try: e = Entry(os.path.join(d, n))
            except GLib.Error: continue
            if e.ours and not any(x in e.command for x in ALREADY): out.append(e)
    return sorted(out, key=lambda e: e.name.casefold())


def switch(ident, on):
    """Turn an entry on or off through a copy in your own folder."""
    mine = os.path.join(user_dir(), ident); src = next((os.path.join(d, ident) for d in folders() if os.path.exists(os.path.join(d, ident))), None)
    if not src: return
    k = GLib.KeyFile(); k.load_from_file(src, GLib.KeyFileFlags.KEEP_COMMENTS | GLib.KeyFileFlags.KEEP_TRANSLATIONS)
    k.set_boolean("Desktop Entry", "Hidden", not on)
    try: k.remove_key("Desktop Entry", "X-GNOME-Autostart-enabled")
    except GLib.Error: pass
    os.makedirs(user_dir(), exist_ok=True); k.save_to_file(mine)


def add(name, command, icon=""):
    os.makedirs(user_dir(), exist_ok=True)
    base = "".join(c if c.isalnum() else "-" for c in name).strip("-").lower() or "item"
    n, p = 1, os.path.join(user_dir(), base + ".desktop")
    while os.path.exists(p): n += 1; p = os.path.join(user_dir(), "%s-%d.desktop" % (base, n))
    k = GLib.KeyFile()
    for a, b in (("Type", "Application"), ("Name", name), ("Exec", command), ("Icon", icon)): b and k.set_string("Desktop Entry", a, b)
    k.save_to_file(p)
    return p
