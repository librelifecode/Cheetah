#!/usr/bin/env python3
"""Accent colours, the pinstripes switch, the Dock's reset button and the wallpaper folder. Needs a display (any)."""
import os
import re
import sys
import tempfile
import unittest
from unittest import mock

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import accents, data_path, ui                               # noqa: E402
from cheetah.config import Config, conf                                  # noqa: E402
from cheetah.finder import desktop                                       # noqa: E402
from cheetah.prefs import personal                                       # noqa: E402
from cheetah.ui import GdkPixbuf, GLib, Gtk                              # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
THEMES = os.path.join(ROOT, "data", "themes")
STRIPES = re.compile(r"repeating-linear-gradient\(to bottom, \S+ 0px, \S+ 2px")


def forget(): [conf.unset(g, k) for g, k in (("appearance", "accent"), ("appearance", "dark"), ("appearance", "pinstripes"), ("dock", "size"), ("desktop", "folder"), ("desktop", "wallpaper"), ("desktop", "random"))]


class Accents(unittest.TestCase):
    def test_the_window_manager_has_the_same_colours(self):
        with open(os.path.join(ROOT, "src", "accent.h")) as f: rows = re.findall(r'\{ "(\w+)", "([\w-]+)", \{ ([^}]+) \}, \{ ([^}]+) \} \}', f.read())
        have = [(n, t, *(tuple(float(x) for x in c.split(",")) for c in cs)) for n, t, *cs in rows]
        self.assertEqual(have, [(k, a.theme, *(tuple(round(x, 3) for x in c) for c in a.gel[:2])) for k, a in accents.ACCENTS.items()])

    def test_every_look_has_its_theme_and_picture(self):
        for k, a in accents.ACCENTS.items():
            self.assertTrue(os.path.exists(data_path("wallpapers", a.picture)), k)
            for plain in (False, True):
                for dark in (False, True):
                    d = os.path.join(THEMES, accents.theme_name(k, plain, dark))
                    for v in ("gtk-3.0", "gtk-4.0"):
                        with open(os.path.join(d, v, "gtk.css")) as f: css = f.read()
                        self.assertEqual(bool(STRIPES.search(css)), not plain, d)
                        for u in set(re.findall(r'url\("([^"]+)"\)', css)): self.assertTrue(os.path.exists(os.path.join(d, v, u)), (d, u))
                    p, bad = Gtk.CssProvider(), []
                    p.connect("parsing-error", lambda p, s, e: bad.append(e.message)); p.load_from_path(os.path.join(d, "gtk-3.0", "gtk.css")); self.assertEqual(bad, [], d)

    def test_scroll_bar_arrows_are_not_stretched(self):
        """GTK stretches an arrow to fill its button's content box, so the two have to be the same size."""
        for d in sorted(os.listdir(THEMES)):
            g = os.path.join(THEMES, d, "gtk-3.0")
            with open(os.path.join(g, "gtk.css")) as f: css = f.read()
            box = tuple(int(x) for x in re.search(r"\nscrollbar button { min-width: (\d+)px; min-height: (\d+)px;", css).groups())
            arrows = re.findall(r'-gtk-scaled\(url\("([^"]+/arrow-\w+\.png)"\), url\("([^"]+/arrow-\w+@2\.png)"\)\)', css); self.assertEqual(len(arrows), 4, d)
            for pair in arrows:
                for k, u in enumerate(pair, 1):
                    i, w, h = GdkPixbuf.Pixbuf.get_file_info(os.path.join(g, u)); self.assertEqual((w, h), (box[0] * k, box[1] * k), (d, u))

    def test_names(self):
        self.addCleanup(forget); forget(); self.assertEqual(ui.theme_name(), "Cheetah")
        conf.set_many("appearance", dict(accent="teal", pinstripes=False, dark=True)); self.assertEqual(ui.theme_name(), "Cheetah-Teal-Plain-Dark")
        self.assertEqual(os.path.basename(desktop.picture_path()), "Aqua Teal.jpg")
        conf.set("appearance", "accent", "no such colour"); self.assertEqual(ui.theme_name(), "Cheetah-Plain-Dark")


class Defaults(unittest.TestCase):
    def test_the_file_for_everyone_counts(self):
        d = TMP.name + "/etc"; os.makedirs(d + "/cheetah", exist_ok=True)
        with open(d + "/cheetah/cheetah.conf", "w") as f: f.write("[dock]\nsize=60\n")
        self.addCleanup(forget)
        with mock.patch.object(GLib, "get_system_config_dirs", return_value=[d]):
            c = Config(); c.set("dock", "size", 90); self.assertEqual((c.get("dock", "size"), c.default("dock", "size")), (90, 60))
            c.unset("dock", "size"); self.assertEqual((c.get("dock", "size"), Config().get("dock", "size")), (60, 60))

    def test_the_button(self):
        self.addCleanup(forget); forget(); p = personal.Dock(None); self.addCleanup(p.destroy)
        scale, reset = next(w for w in walk(p) if isinstance(w, Gtk.Scale) and w.get_adjustment().get_lower() == 24), button(p, "Reset to Default")
        self.assertFalse(reset.get_sensitive())
        conf.set("dock", "size", 80); p.sync(); self.assertTrue(reset.get_sensitive()); self.assertEqual(scale.get_value(), 80)
        scale.set_value(90); reset.clicked()                                    # the slider had not been written yet
        self.assertFalse(p.late); self.assertEqual((conf.get("dock", "size"), scale.get_value(), reset.get_sensitive()), (48, 48, False))


class Folder(unittest.TestCase):
    def setUp(self):
        forget(); self.addCleanup(forget); self.d = tempfile.mkdtemp(dir=TMP.name); os.makedirs(self.d + "/more"); os.makedirs(self.d + "/.hidden")
        self.pics = [os.path.join(self.d, n) for n in ("a.jpg", "b.PNG", "more/c.webp")]
        for p in self.pics + [self.d + "/notes.txt", self.d + "/.hidden/d.jpg"]: open(p, "w").close()

    def test_changing_goes_through_it(self):
        self.assertEqual(desktop.next_picture(self.pics[0]), self.pics[1]); self.assertEqual(desktop.next_picture(self.pics[1]), self.pics[0])       # one folder only
        conf.set("desktop", "folder", self.d); self.assertEqual(desktop.pictures(self.d), self.pics)
        now, seen = desktop.picture_path(), []
        for _ in range(4): now = desktop.next_picture(now); seen.append(now)
        self.assertEqual(seen, self.pics + self.pics[:1])
        conf.set("desktop", "random", True); self.assertIn(desktop.next_picture(self.pics[0]), self.pics[1:])
        conf.set("desktop", "folder", self.d + "/gone"); self.assertEqual(desktop.next_picture(self.pics[0]), self.pics[1])

    def test_the_pane(self):
        p = personal.DesktopPane(None); self.addCleanup(p.destroy); off = button(p, "Don't Use")
        self.assertEqual((p.folder.get_text(), off.get_sensitive(), p.places.get_active_text()), ("None", False, "Cheetah Pictures"))
        with mock.patch.object(personal, "file_dialog", side_effect=lambda w, folders, done: done(self.d)): p.places.set_active_id("?")
        self.assertEqual(conf.get("desktop", "folder"), self.d); self.assertEqual((p.folder.get_text(), p.places.get_active_id()), (os.path.basename(self.d), self.d))
        p.sync(); self.assertTrue(off.get_sensitive()); off.clicked()
        self.assertEqual((conf.get("desktop", "folder"), p.folder.get_text(), p.places.get_active_text()), ("", "None", "Cheetah Pictures"))


def walk(w):
    yield w
    if isinstance(w, Gtk.Container):
        for c in w.get_children(): yield from walk(c)


def button(p, text): return next(w for w in walk(p) if isinstance(w, Gtk.Button) and w.get_label() == text)


if __name__ == "__main__": unittest.main()
