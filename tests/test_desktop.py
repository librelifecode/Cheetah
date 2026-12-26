#!/usr/bin/env python3
"""Launchpad's layout, the Mac-style names and the hot corners. Needs a display (any)."""
import os
import sys
import tempfile
import unittest

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
os.environ.setdefault("CHEETAH_DRY_RUN", "1")
os.environ["XDG_RUNTIME_DIR"] = TMP.name + "/run"
os.makedirs(TMP.name + "/run", mode=0o700, exist_ok=True)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import names                                                # noqa: E402
from cheetah import appdb                                                # noqa: E402
from cheetah.shell import corners, launchpad                             # noqa: E402


class App:
    def __init__(self, ident, name, cats=""): self.ident, self.name, self.cats = ident, name, cats
    def get_id(self): return self.ident
    def get_name(self): return self.name
    def get_categories(self): return self.cats


APPS = [App("org.cheetah.Finder.desktop", "Finder"), App("org.cheetah.Calculator.desktop", "Calculator", "Utility;"),
        App("org.cheetah.Terminal.desktop", "Terminal", "System;TerminalEmulator;"), App("zeta.desktop", "Zeta", "Graphics;"),
        App("alpha.desktop", "Alpha", "Office;"), App("mines.desktop", "Mines", "Game;LogicGame;"), App("org.gnome.Chess.desktop", "Chess", "Game;BoardGame;"),
        App("tool.desktop", "Partitioner", "System;Settings;")]


class Launchpad(unittest.TestCase):
    def test_default_layout(self):
        L = launchpad.default_layout(APPS)
        self.assertEqual(L[:3], ["org.cheetah.Finder.desktop", "org.cheetah.Calculator.desktop", "org.gnome.Chess.desktop"])
        self.assertEqual(L[3], {"folder": "Utilities", "apps": ["org.cheetah.Terminal.desktop", "tool.desktop"]})
        self.assertEqual(L[4:6], ["alpha.desktop", "zeta.desktop"])            # the rest, A to Z
        self.assertEqual(L[-1], {"folder": "Games", "apps": ["mines.desktop"]})

    def test_reconcile_keeps_the_order_and_files_new_programs(self):
        saved = ["zeta.desktop", "gone.desktop", {"folder": "Mine", "apps": ["alpha.desktop", "gone2.desktop"]}, {"folder": "Empty", "apps": ["gone3.desktop"]},
                 {"folder": "Games", "apps": []}, "zeta.desktop"]
        L = launchpad.reconcile(saved, APPS[:6])
        self.assertEqual(L[0], "zeta.desktop")
        self.assertEqual(L[1], {"folder": "Mine", "apps": ["alpha.desktop"]})
        self.assertNotIn("gone.desktop", L)
        self.assertFalse(any(isinstance(e, dict) and e["folder"] == "Empty" for e in L))
        self.assertEqual(L.count("zeta.desktop"), 1)
        for k in ("org.cheetah.Finder.desktop", "org.cheetah.Calculator.desktop"): self.assertIn(k, L)
        util = [e for e in L if isinstance(e, dict) and e["folder"] == "Utilities"]
        self.assertEqual(util, [])                                              # no Utilities folder was kept, so Terminal lands at the top level
        self.assertIn("org.cheetah.Terminal.desktop", L)


    def test_folders(self):
        L = ["a", "b", {"folder": "F", "apps": ["c", "d"]}, "e", {"folder": "G", "apps": ["g"]}]
        new = launchpad.gather(L, ["b", "e", "c"], name="New")
        self.assertEqual(L, ["a", {"folder": "New", "apps": ["b", "e", "c"]}, {"folder": "F", "apps": ["d"]}, {"folder": "G", "apps": ["g"]}]); self.assertIs(new, L[1])
        self.assertIs(launchpad.gather(L, ["g", "a", "b"], L[1]), new); self.assertEqual(L, [{"folder": "New", "apps": ["b", "e", "c", "g", "a"]}, {"folder": "F", "apps": ["d"]}])
        launchpad.bring_out(L, ["c", "b"]); self.assertEqual(L, [{"folder": "New", "apps": ["e", "g", "a"]}, "c", "b", {"folder": "F", "apps": ["d"]}])
        launchpad.bring_out(L, ["d"]); self.assertEqual(L[1:], ["c", "b", "d"])


class Grid(unittest.TestCase):
    def test_on_grid(self):
        from cheetah.finder.canvas import on_grid
        want = {"new": (100, 110), "old": (100, 102), "far": (900, 900), "x": (190, 10)}
        self.assertEqual(on_grid(want, 3, 3, 100, 94), {"old": (100, 102), "new": (100, 196), "far": (300, 196), "x": (200, 8)})       # what is in its cell stays there
        self.assertEqual(on_grid({"a": (1, 1), "b": (5, 5)}, 1, 1, 100, 94), {"a": (100, 8), "b": (5, 5)})                         # no room: left alone


class Windows(unittest.TestCase):
    def test_window_action(self):
        class A:
            def __init__(self, *a): self.a = a
            def list_actions(self): return self.a
        f = appdb.window_action
        self.assertEqual([f(A("new-private-window", "new-window")), f(A("NewEmptyWindow")), f(A("new-private-window")), f(A())], ["new-window", "NewEmptyWindow", None, None])


class Names(unittest.TestCase):
    def test_refresh_renames_and_cleans_up(self):
        share = os.path.join(TMP.name, "share"); os.makedirs(share + "/applications", exist_ok=True)
        src = share + "/applications/org.gnome.Logs.desktop"
        with open(src, "w") as f: f.write("[Desktop Entry]\nType=Application\nName=Logs\nName[de]=Protokolle\nX-GNOME-FullName=GNOME Logs\nExec=gnome-logs\nIcon=org.gnome.Logs\n")
        self.assertTrue(names.refresh([share]))
        out = os.path.join(names.folder(), "applications", "org.gnome.Logs.desktop")
        text = open(out).read()
        self.assertIn("Name=Console", text); self.assertIn("X-Cheetah-Renamed=Logs", text); self.assertIn("Icon=org.gnome.Logs", text)
        self.assertNotIn("Protokolle", text); self.assertNotIn("FullName", text)
        self.assertFalse(names.refresh([share]))                              # nothing changed, nothing written
        os.unlink(src)
        self.assertTrue(names.refresh([share]))
        self.assertFalse(os.path.exists(out))

    def test_own_folder_is_not_read(self):
        self.assertEqual(names.originals([names.folder()]), {})


class Corners(unittest.TestCase):
    def test_actions_are_named(self):
        keys = [k for k, _ in corners.ACTIONS]
        for k in ("", "screensaver", "nosaver", "launchpad", "desktop", "lock", "display-sleep"): self.assertIn(k, keys)
        self.assertEqual(corners.KEYS, ("top_left", "top_right", "bottom_left", "bottom_right"))


if __name__ == "__main__": unittest.main()
