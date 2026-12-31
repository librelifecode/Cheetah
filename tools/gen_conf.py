#!/usr/bin/env python3
"""Writes the commented system-wide settings file from the defaults in the code."""
import os, subprocess, sys
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, root)
from cheetah.accents import ACCENTS  # noqa: E402
from cheetah.config import DEFAULTS  # noqa: E402

NOTE = {
    "appearance": "accent: " + ", ".join(list(ACCENTS)[:-1]) + " or " + list(ACCENTS)[-1] + "; pinstripes: the fine lines on windows, menus and the Dock", "windows": "focus: click or sloppy; new_windows: pointer or main; minimize_effect: genie, scale or none; close_effect: fade, shrink, fall, off or none; double_click: minimize, zoom, shade or none",
    "desktop": "mode: fill, fit, stretch, center, tile or span; wallpaper: empty for the one that goes with the accent; folder: where your pictures are, empty for none", "dock": "items: .desktop names and folders, separated by ';'; position: bottom, left or right",
    "keyboard": "layout: empty keeps the system's keyboard", "power": "minutes, 0 for never; lid: suspend, lock or nothing; button, the power button: ask, sleep, shutdown or nothing", "screensaver": "style: paws, stars, waves, clock or blank",
    "notifications": "position: top-right, top-left, bottom-right or bottom-left; muted: program names separated by ';'",
    "corners": "what a screen corner does: screensaver, nosaver, launchpad, expose, expose-app, desktop, lock, display-sleep, or empty",
    "access": "delays in milliseconds; mouse_keys moves the pointer with the number pad",
    "clipboard": "size: how many things to remember; keep: also after logging out, on the disk",
    "calendar": "view: day, week or month; day_start: hour; week_start: 0 Monday, 5 Saturday, 6 Sunday, empty for the usual one; reminder: seconds before, -1 for none; sync: minutes, 0 for never",
    "dictionary": "server: ask a dictionary server, which is then told every word; off: sources left out, separated by ';'",
    "photos": "library: empty for Photos Library in your Pictures folder; after_import: keep or delete the originals on a camera or phone, which is asked again each time",
    "characters": "paste: put the character in the program in front; tone: of the skin, 0 to 5",
    "weather": "allowed: Weather may ask open-meteo.com about your cities; units: metric or imperial, empty for the usual ones; refresh: minutes",
    "camera": "device: empty for the first one; folder: empty for one in your Pictures folder",
    "spelling": "textedit, stickies: check while typing; language: such as en_GB, empty for the one you use",
    "grab": "folder: empty for Screenshots in your Pictures folder, and the Desktop for movies; sound: none, computer, microphone or both",
    "welcome": "startup: open the welcome window when Cheetah starts; seen: the last update notes shown",
    "nightlight": "mode: off, on or schedule; from, to: hours and minutes; warmth: colour temperature in kelvin, lower is warmer",
    "international": "locale names as 'locale -a' lists them, e.g. de_DE.UTF-8; empty keeps the system's",
}
print("# Settings for everyone on this computer. Each person's own choices, made in System\n# Preferences, are kept in ~/.config/cheetah/cheetah.conf and win over these.\n# Remove the '#' in front of a line to change it. Percentages, times and sizes are plain numbers.")
for g, d in DEFAULTS.items():
    print("\n[%s]" % g)
    if g in NOTE: print("# " + NOTE[g])
    for k, v in d.items(): print("#%s=%s" % (k, str(v).lower() if isinstance(v, bool) else v))
print("\n# A tracking speed for one mouse, touchpad or TrackPoint, by the name 'xinput list' shows, -1.0 to 1.0.\n# Any other uses speed under [mouse].\n[mouse_speed]\n#TPPS/2 IBM TrackPoint=0.5")
print("\n# Key combinations, several separated by ';'. An empty value switches one off.\n[shortcuts]")
out = subprocess.run([os.path.join(root, "build", "cheetah-wm"), "--shortcuts"], capture_output=True, text=True).stdout
for l in out.splitlines(): print("#" + l)
print("\n# Your own commands, for example\n# Super+b=firefox\n[commands]")
