"""Settings shared by every part of the desktop.

One INI file, ~/.config/cheetah/cheetah.conf. The window manager and the Python
programs all watch it, so writing a value is all it takes to apply it."""
import os

from gi.repository import Gio, GLib

DEFAULTS = {
    "appearance": dict(accent="blue", theme="", icon_theme="Cheetah", font="Lucida Grande,DejaVu Sans 9", mono_font="Monaco,DejaVu Sans Mono 9",
                       cursor_theme="default", cursor_size=24, dpi=96, animations=True, antialias=1, hint_style="hintslight", rgba="none", click_jumps=False, recent_items=10, dark=False, pinstripes=True),
    "windows": dict(compositing=True, shadows=True, sheets=True, snap=True, focus="click", new_windows="pointer", minimize_effect="genie", close_effect="fade", double_click="minimize", workspaces=4, mouse_modifier="Super"),
    "desktop": dict(wallpaper="", folder="", mode="fill", color="#2f5b9d", icons=True, grid=False, icon_size=48, show_disks=True, show_home=False, hide_desktop_files=False, single_click=False, rotate=0, random=False),
    "dock": dict(items="", position="bottom", size=48, magnify=True, magnified=96, autohide=False, bounce=True, minimize_into_app=False, indicators=True, has_launchpad=False, every_display=False),
    "menubar": dict(global_menu=True, clock=True, clock_24h=False, clock_seconds=False, clock_day=True, clock_date=False, volume=True, battery=True, battery_percent=False, network=True, workspaces=True, clipboard=False, notifications=True, every_display=False),
    "keyboard": dict(repeat=True, repeat_delay=400, repeat_rate=30, layout="", variant="", options="", numlock=False),
    "mouse": dict(speed=0.0, left_handed=False, natural=False, tap=True, double_click=400, drag_threshold=8, ctrl_click=False),
    "power": dict(blank=10, sleep_battery=20, sleep_ac=0, lock_on_sleep=True, lid="suspend", button="ask"),
    "screensaver": dict(enabled=True, minutes=10, lock=True, style="paws"),
    "nightlight": {"mode": "off", "from": "20:00", "to": "07:00", "warmth": 4000},
    "sound": dict(event_sounds=True, volume_feedback=True),
    "notifications": dict(enabled=True, quiet=False, position="top-right", seconds=6, sound=False, muted=""),
    "corners": dict(top_left="", top_right="", bottom_left="", bottom_right=""),
    "access": dict(sticky_keys=False, sticky_beep=True, slow_keys=False, slow_delay=300, bounce_keys=False, bounce_delay=300, mouse_keys=False, mouse_speed=10),
    "international": dict(language="", formats=""),
    "preferences": dict(toolbar="displays;sound;network;desktop"),
    "finder": dict(view="icon", show_hidden=False, folders_first=True, toolbar=True, sort="name", sort_reversed=False, icon_size=48, new_window="home", confirm_trash=True, confirm_delete=True, archive_format="zip", sidebar=True),
    "clipboard": dict(history=True, size=40, keep=False, paste=True),
    "calendar": dict(view="month", sidebar=True, day_start=8, week_start="", reminder=-1, sync=15, last=""),
    "dictionary": dict(server=False, host="dict.org", database="*", off="", asked=False, size=10),
    "grab": dict(folder="", pointer=False, sound="none"),
    "photos": dict(library="", size=128, sort="taken", after_import="keep"),
    "characters": dict(recent="", paste=True, tone=0),
    "weather": dict(allowed=False, places="", at=0, units="", refresh=30),
    "camera": dict(device="", mirror=True, countdown=True, flash=True, effect="none", folder=""),
    "spelling": dict(textedit=True, stickies=True, language=""),
    "session": dict(confirm_logout=True, autostart=True, reopen=True),
    "welcome": dict(startup=True, seen=""),
    "terminal": dict(font="Monaco,DejaVu Sans Mono 10", foreground="#000000", background="#ffffff", opacity=1.0, scrollback=10000, cursor="block", bell=False, columns=80, rows=24),
}


def path():
    return os.environ.get("CHEETAH_CONFIG") or os.path.join(GLib.get_user_config_dir(), "cheetah", "cheetah.conf")


class Config:
    def __init__(self):
        self._watchers, self._monitor, self._pending = [], None, 0
        self.load()

    def load(self):
        self._data = {}
        self._user = GLib.KeyFile()
        for d in reversed(GLib.get_system_config_dirs()): self._merge(os.path.join(d, "cheetah", "cheetah.conf"))
        self._system = dict(self._data)
        self._merge(path(), self._user)

    def _merge(self, file, k=None):
        k = k or GLib.KeyFile()
        try: k.load_from_file(file, GLib.KeyFileFlags.KEEP_COMMENTS)
        except GLib.Error: return
        for g in k.get_groups()[0]:
            for key in k.get_keys(g)[0]:
                try: self._data[(g, key)] = k.get_string(g, key)
                except GLib.Error: pass

    def get(self, group, key, default=None): return self._typed(self._data, group, key, default)

    def default(self, group, key):
        """What the setting is until the user changes it: from the file for everyone, or from the code."""
        return self._typed(self._system, group, key)

    @staticmethod
    def _typed(data, group, key, default=None):
        d = DEFAULTS.get(group, {}).get(key, default)
        v = data.get((group, key))
        if v is None: return d
        try:
            if isinstance(d, bool): return v.strip().lower() in ("1", "true", "yes")
            if isinstance(d, int): return int(float(v))
            if isinstance(d, float): return float(v)
        except ValueError: return d
        return v

    def set(self, group, key, value):
        self.set_many(group, {key: value})

    def set_many(self, group, values):
        """Merge into the file on disk, so two programs never undo each other."""
        k = GLib.KeyFile()
        try: k.load_from_file(path(), GLib.KeyFileFlags.KEEP_COMMENTS)
        except GLib.Error: pass
        for key, value in values.items():
            s = str(value).lower() if isinstance(value, bool) else str(value)
            k.set_string(group, key, s)
            self._data[(group, key)] = s
        os.makedirs(os.path.dirname(path()), mode=0o700, exist_ok=True)
        k.save_to_file(path())

    def unset(self, group, key):
        k = GLib.KeyFile()
        try:
            k.load_from_file(path(), GLib.KeyFileFlags.KEEP_COMMENTS)
            k.remove_key(group, key)
            k.save_to_file(path())
        except GLib.Error: pass
        self._data.pop((group, key), None)
        if (group, key) in self._system: self._data[(group, key)] = self._system[(group, key)]

    def keys(self, group):
        return [k for g, k in self._data if g == group]

    def watch(self, fn):
        """Call fn() whenever the file changes."""
        self._watchers.append(fn)
        if self._monitor: return
        os.makedirs(os.path.dirname(path()), mode=0o700, exist_ok=True)
        self._monitor = Gio.File.new_for_path(path()).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None)
        self._monitor.connect("changed", self._changed)

    def unwatch(self, fn):
        if fn in self._watchers: self._watchers.remove(fn)

    def _changed(self, *a):
        if self._pending: GLib.source_remove(self._pending)
        self._pending = GLib.timeout_add(80, self._fire)

    def _fire(self):
        self._pending = 0
        self.load()

        for fn in list(self._watchers): fn()
        return False


conf = Config()
