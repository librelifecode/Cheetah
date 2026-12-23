#!/usr/bin/env python3
"""The welcome window: its notes, its switch and its icon button. Needs a display (any)."""
import os
import sys
import tempfile
import time
import unittest
from unittest import mock

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import iconthemes                                           # noqa: E402
from cheetah.apps import welcome as W                                    # noqa: E402
from cheetah.config import conf                                          # noqa: E402
from cheetah.ui import Gio, GLib                                         # noqa: E402


def spin(until, limit=10):
    c, end = GLib.MainContext.default(), time.monotonic() + limit
    while not until() and time.monotonic() < end: c.iteration(False) or time.sleep(.003)
    return until()


class Notes(unittest.TestCase):
    def test_reading(self):
        p = TMP.name + "/n.md"
        with open(p, "w") as f: f.write("# Title\n- not shown\n\n## B\n\n- one\n  goes on\n- two\n## A\n- x\n")
        self.assertEqual(W.notes(p), [("B", ["one goes on", "two"]), ("A", ["x"])]); self.assertEqual(W.notes(p + "?"), [])

    def test_the_shipped_notes(self):
        n = W.notes(); self.assertTrue(n and all(t and c for t, c in n)); self.assertEqual(len({t for t, _ in n}), len(n))

    def test_first_page(self): self.assertEqual([W.first_page(*a) for a in (("B", ""), ("B", "B"), ("B", "A"), ("", "A"))], ["welcome", "welcome", "new", "welcome"])


class Window(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = W.WelcomeApp(); cls.app.set_flags(Gio.ApplicationFlags.NON_UNIQUE); cls.app.register(None)

    def setUp(self):
        for g, k in (("welcome", "startup"), ("welcome", "seen"), ("appearance", "icon_theme")): conf.unset(g, k)
        self.w = W.Welcome(self.app); self.addCleanup(lambda: self.w.gone or self.w.destroy())

    def test_switch_and_notes_after_an_update(self):
        self.assertTrue(self.w.startup.get_active()); self.w.startup.set_active(False); self.assertFalse(conf.get("welcome", "startup"))
        self.assertEqual(self.w.stack.get_visible_child_name(), "welcome"); self.assertEqual(conf.get("welcome", "seen"), W.notes()[0][0])
        conf.set("welcome", "seen", "older"); w = W.Welcome(self.app); self.assertEqual(w.stack.get_visible_child_name(), "new"); w.destroy()

    def test_nothing_is_fetched_until_the_button_is_pressed(self):
        with mock.patch.object(iconthemes, "install", return_value="github.x") as get:
            for _ in range(3): self.w.go_on()
            spin(lambda: False, .1); get.assert_not_called()
            self.w.get_theme.clicked(); self.assertEqual(self.w.get_theme.get_label(), "Stop")
            self.assertTrue(spin(lambda: not self.w.fetching)); self.assertEqual(get.call_args[0][0], W.THEME)
        self.assertEqual(conf.get("appearance", "icon_theme"), "github.x")

    def test_trouble_changes_nothing(self):
        with mock.patch.object(iconthemes, "install", side_effect=iconthemes.Trouble("no")), mock.patch.object(W, "alert") as said:
            self.w.get_theme.clicked(); self.assertTrue(spin(lambda: not self.w.fetching))
        self.assertEqual(said.call_args[0][2], "no"); self.assertEqual(conf.get("appearance", "icon_theme"), "Cheetah")

    def test_closing_stops_the_download(self):
        def slow(address, progress, stopped):
            while not stopped(): time.sleep(.01)
            raise iconthemes.Cancelled()
        with mock.patch.object(iconthemes, "install", side_effect=slow):
            self.w.get_theme.clicked(); f = self.w.fetching; self.w.destroy(); self.assertTrue(f.stopped.is_set()); self.assertTrue(spin(lambda: not self.w.fetching))


if __name__ == "__main__": unittest.main()
