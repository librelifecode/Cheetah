#!/usr/bin/env python3
"""Settings, monitors, login items, network parsing, calculator and archives. Needs a display (any)."""
import io
import os
import sys
import tarfile
import tempfile
import time
import unittest
from unittest import mock

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.update(CHEETAH_CONFIG=TMP.name + "/cheetah.conf", XDG_CONFIG_HOME=TMP.name + "/config", XDG_CONFIG_DIRS=TMP.name + "/etc", CHEETAH_DRY_RUN="1")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import autostart, displays, netman                          # noqa: E402
from cheetah.apps import calculator, expander                            # noqa: E402
from cheetah.config import DEFAULTS, Config                              # noqa: E402
from cheetah.ui import GLib                                              # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
# made up, in the format of "xrandr --props"
XRANDR = """Screen 0: minimum 8 x 8, current 3840 x 1080, maximum 32767 x 32767
DP-1 connected primary 1920x1080+0+0 (normal left inverted right x axis y axis) 531mm x 299mm
\tEDID: 
\t\t00ffffffffffff0004720000aabbccdd
\t\t000000fc0054657374204d6f6e0a2020
\tnon-desktop: 0 
\t\tsupported: 0, 1
   1920x1080     60.00*+  75.00    50.00  
   1280x720      60.00    50.00  
   1920x1080i    30.00  
HDMI-1 connected 1080x1920+1920+-100 left (normal left inverted right x axis y axis) 509mm x 286mm
   1920x1080     60.00*+
   800x600       56.25  
HDMI-2 disconnected (normal left inverted right x axis y axis)
VGA-1 connected (normal left inverted right x axis y axis)
   1024x768      60.00 +
"""


class Settings(unittest.TestCase):
    def test_types_and_persistence(self):
        c = Config()
        self.assertEqual(c.get("dock", "size"), 48)
        c.set_many("dock", dict(size=64, magnify=False)); c.set("mouse", "speed", .5); c.set("desktop", "wallpaper", "/a b/ü;=#.jpg")
        d = Config()
        self.assertEqual((d.get("dock", "size"), d.get("dock", "magnify"), d.get("mouse", "speed"), d.get("desktop", "wallpaper")), (64, False, .5, "/a b/ü;=#.jpg"))
        d.unset("dock", "size"); self.assertEqual(Config().get("dock", "size"), 48)

    def test_damaged_values_fall_back(self):
        with open(os.environ["CHEETAH_CONFIG"], "w") as f: f.write("[dock]\nsize=huge\n[keyboard]\nrepeat_rate=30.0\n")
        c = Config()
        self.assertEqual((c.get("dock", "size"), c.get("keyboard", "repeat_rate")), (48, 30))

    def test_two_programs_do_not_undo_each_other(self):
        a, b = Config(), Config()
        a.set("dock", "position", "left"); b.set("dock", "autohide", True)
        self.assertEqual((Config().get("dock", "position"), Config().get("dock", "autohide")), ("left", True))

    def test_system_file_matches_the_code(self):
        k = GLib.KeyFile()
        with open(os.path.join(ROOT, "data/etc/cheetah.conf")) as f: k.load_from_data("\n".join(l[1:] if l.startswith("#") and "=" in l and not l.startswith("# ") else l for l in f.read().splitlines()), 2 ** 64 - 1, GLib.KeyFileFlags.NONE)
        for g, d in DEFAULTS.items(): self.assertEqual(set(k.get_keys(g)[0]), set(d), g)


class Displays(unittest.TestCase):
    def setUp(self): self.o = {o.name: o for o in displays.parse(XRANDR)}

    def test_parse(self):
        dp, hd, off, vga = (self.o[n] for n in ("DP-1", "HDMI-1", "HDMI-2", "VGA-1"))
        self.assertEqual((dp.on, dp.primary, dp.mode, dp.rate, dp.best, dp.title, dp.mm), (True, True, "1920x1080", 60.0, "1920x1080", "Test Mon", 531))
        self.assertEqual(dp.modes["1920x1080"], [60.0, 75.0, 50.0])
        self.assertEqual((hd.rotation, hd.x, hd.y, hd.size()), ("left", 1920, -100, (1080, 1920)))
        self.assertEqual((off.connected, vga.connected, vga.on), (False, True, False))

    def test_plan(self):
        p = displays.plan(self.o.values())
        self.assertEqual(p[:11], ["xrandr", "--output", "DP-1", "--mode", "1920x1080", "--rate", "60.00", "--pos", "0x0", "--rotate", "normal"])
        self.assertIn("--primary", p); self.assertNotIn("HDMI-2", p)

    def test_size_of_things(self):
        t = XRANDR.replace("1920x1080+0+0", "960x540+0+0").replace("+1920+-100", "+960+0")
        dp, hd = displays.parse(t)[:2]
        self.assertEqual((dp.zoom, dp.zoomed, dp.size(), hd.zoom, hd.zoomed), (200, True, (960, 540), 100, False))
        p = displays.plan([dp]); self.assertEqual(p[p.index("--scale"):][:4], ["--scale", "0.5x0.5", "--filter", "nearest"])
        dp.zoom = 100; p = displays.plan([dp]); self.assertEqual(p[p.index("--scale") + 1], "1x1")      # back to normal has to be said once
        self.assertNotIn("--scale", displays.plan(displays.parse(XRANDR)))                             # but never where nothing was stretched
        hd.zoom = 150; self.assertEqual(hd.size(), (720, 1280))                                        # it is turned
        for z in displays.SIZES:                                                                       # every size is found again in what xrandr reports
            dp.zoom = z; w, h = dp.size(); self.assertEqual(displays.parse(XRANDR.replace("1920x1080+0+0", "%dx%d+0+0" % (w, h)))[0].zoom, z)

    def test_suggested_size(self):
        o = displays.Output("eDP-1"); o.modes, o.mode = {"2880x1800": [60.0]}, "2880x1800"
        for mm, z in ((290, 200), (344, 200), (610, 125), (0, 100), (1600, 100)): o.mm = mm; self.assertEqual(o.suggested(), z, mm)
        self.assertEqual(self.o["DP-1"].suggested(), 100)

    def test_a_driver_that_cannot_stretch(self):
        """The first command fails and leaves the display dark; a second one lights it without the size."""
        a = list(self.o.values()); self.o["DP-1"].zoom = 200; displays.save(a); ran = []
        real = displays.read, displays.subprocess
        displays.read = lambda: displays.parse(XRANDR)
        displays.subprocess = type("S", (), dict(run=staticmethod(lambda cmd, **kw: ran.append(cmd) or type("R", (), dict(returncode="--scale" in cmd)))))
        try: self.assertTrue(displays.restore())
        finally: displays.read, displays.subprocess = real
        self.assertEqual(["--scale" in r for r in ran], [True, False])
        self.assertIn("1920x0", ran[1])

    def test_saved_size(self):
        a = list(self.o.values()); self.o["DP-1"].zoom = 150; displays.save(a)
        self.assertEqual([o.zoom for o in displays.saved(displays.parse(XRANDR))[:2]], [150, 100])

    def test_new_monitor_goes_to_the_right_and_a_lost_one_is_switched_off(self):
        n = {o.name: o for o in displays.arrange(list(self.o.values()))}
        self.assertEqual((n["VGA-1"].on, n["VGA-1"].x, n["VGA-1"].mode), (True, 3000, "1024x768"))
        self.assertEqual(min(o.y for o in n.values() if o.on), 0)
        n["DP-1"].connected = False
        left = displays.arrange(list(n.values()))
        self.assertFalse(n["DP-1"].on); self.assertEqual(sum(o.primary for o in left if o.on), 1); self.assertEqual(min(o.x for o in left if o.on), 0)
        self.assertIsNone(displays.arrange(left))

    def test_saved_arrangement(self):
        a = list(self.o.values()); self.o["HDMI-1"].x = 0; self.o["DP-1"].x = 1080; displays.save(a)
        b = displays.saved(displays.parse(XRANDR)); self.assertEqual([o.x for o in b[:2]], [1080, 0])
        self.assertIsNone(displays.saved(displays.parse(XRANDR.replace("800x600", "801x600").replace("1920x1080     60.00*+\n", "1600x900      60.00*+\n"))))


class LoginItems(unittest.TestCase):
    def test_rules(self):
        d = TMP.name + "/etc/autostart"; os.makedirs(d, exist_ok=True)
        for n, extra in (("yes", ""), ("only", "OnlyShowIn=GNOME;\n"), ("not", "NotShowIn=Cheetah;\n"), ("ours", "OnlyShowIn=GNOME;Cheetah;\n"), ("gone", "TryExec=/no/such/program\n"), ("hidden", "Hidden=true\n")):
            with open("%s/%s.desktop" % (d, n), "w") as f: f.write("[Desktop Entry]\nType=Application\nName=%s\nExec=true\n%s" % (n, extra))
        with open(d + "/lock.desktop", "w") as f: f.write("[Desktop Entry]\nType=Application\nName=L\nExec=light-locker\n")
        # GLib keeps the first answer for the system folders, and another test may have asked already
        p = mock.patch.object(autostart, "folders", lambda: [autostart.user_dir(), d]); p.start(); self.addCleanup(p.stop)
        on = lambda: {e.name for e in autostart.entries() if e.on}
        self.assertEqual(on(), {"yes", "ours"})
        autostart.switch("yes.desktop", False); self.assertEqual(on(), {"ours"})
        autostart.switch("yes.desktop", True); self.assertEqual(on(), {"yes", "ours"})
        p = autostart.add("Näme / x", "sleep 1"); self.assertTrue(p.startswith(autostart.user_dir())); self.assertIn("Näme / x", on())


class Network(unittest.TestCase):
    def test_colons_and_signal(self):
        self.assertEqual(netman.split_terse(r"*:My\:Net\\:80:WPA2"), ["*", "My:Net\\", "80", "WPA2"])
        self.assertEqual([netman.bars(n) for n in (0, 31, 56, 99)], ["▂", "▂▄", "▂▄▆", "▂▄▆█"])


class Sums(unittest.TestCase):
    def calc(self, keys):
        e = calculator.Engine()
        for k in keys.split():
            if k in ("+", "−", "×", "÷", "xʸ"): e.operator(k)
            elif k == "=": e.equals()
            elif k in "()": e.paren(k == "(")
            elif k[0].isdigit() or k[0] == ".": [e.digit(c) for c in k]
            else: e.unary(k)
        return e.text

    def test_sums(self):
        for keys, want in (("2 + 3 × 4 =", "14"), ("( 2 + 3 ) × 4 =", "20"), ("0.1 + 0.2 =", "0.3"), ("5 + = =", "15"), ("7 ÷ 0 =", "Error"), ("200 + 10 % =", "220"), ("9 √", "3"), ("2 xʸ 10 =", "1024"), ("5 x!", "120"), ("3 − + 4 =", "7"), ("1 ÷ 3 × 3 =", "1"), ("2 √ x² + 1 =", "3"), ("1 ÷ 3 = ± =", "-0.11111111111111")):
            with self.subTest(keys): self.assertEqual(self.calc(keys), want)


class Archives(unittest.TestCase):
    def expand(self, path):
        got = []
        expander.Task(path, os.path.dirname(path), lambda t, r, e: got.append((r, e)))
        c, end = GLib.MainContext.default(), time.monotonic() + 15
        while not got and time.monotonic() < end: c.iteration(False) or time.sleep(.005)
        return got[0]

    def test_nothing_escapes_the_folder(self):
        d = tempfile.mkdtemp(dir=TMP.name); p = d + "/a.tar.gz"
        with tarfile.open(p, "w:gz") as t:
            for n, body in (("ok.txt", b"fine"), ("../outside.txt", b"bad")):
                i = tarfile.TarInfo(n); i.size = len(body); t.addfile(i, io.BytesIO(body))
            for n, to in (("evil", "/etc"), ("good", "ok.txt")): i = tarfile.TarInfo(n); i.type, i.linkname = tarfile.SYMTYPE, to; t.addfile(i)
        r, err = self.expand(p)
        self.assertFalse(os.path.exists(TMP.name + "/outside.txt")); self.assertFalse(os.path.exists(d + "/outside.txt"))
        if r: self.assertFalse(os.path.islink(r + "/evil")); self.assertEqual(os.readlink(r + "/good"), "ok.txt")
        self.assertEqual([n for n in os.listdir(d) if n.startswith(".expanding")], [])

    def test_single_item_and_damage(self):
        d = tempfile.mkdtemp(dir=TMP.name)
        with tarfile.open(d + "/one.tar", "w") as t: i = tarfile.TarInfo("only.txt"); i.size = 1; t.addfile(i, io.BytesIO(b"x"))
        self.assertEqual(self.expand(d + "/one.tar"), (d + "/only.txt", None)); self.assertEqual(self.expand(d + "/one.tar"), (d + "/only 2.txt", None))
        with open(d + "/bad.tar.gz", "wb") as f: f.write(b"not an archive")
        r, err = self.expand(d + "/bad.tar.gz"); self.assertIsNone(r); self.assertTrue(err)


if __name__ == "__main__": unittest.main()
