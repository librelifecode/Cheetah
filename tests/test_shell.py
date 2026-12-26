#!/usr/bin/env python3
"""Missed notifications, sums and files in the launcher, and what the portal says about dark mode. Needs a display (any)."""
import os
import shutil
import sys
import tempfile
import time
import unittest

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
os.environ.setdefault("CHEETAH_DRY_RUN", "1")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import carry, portal, sums                                         # noqa: E402
from cheetah.config import conf                                          # noqa: E402
from cheetah.shell import clipboard, dialogs, notify                                # noqa: E402
from cheetah.ui import Gdk, GLib                                         # noqa: E402


def pump(until, limit=8):
    end = time.monotonic() + limit
    while not until():
        if time.monotonic() > end: raise TimeoutError
        GLib.MainContext.default().iteration(False) or time.sleep(.003)


class Bus:
    """Notes the signals and who is there; nothing leaves the test."""

    def __init__(self): self.sent, self.here = [], True
    def register_object(self, *a): return 1
    def emit_signal(self, dest, path, iface, name, v): self.sent.append((name,) + v.unpack())
    def call_sync(self, *a): return GLib.Variant("(b)", (self.here,))


class Sums(unittest.TestCase):
    def test_answers(self):
        for s, want in (("2+2", "4"), ("12 x 7", "84"), ("(3+4)²", "49"), ("20% of 80", "16"), ("50+10%", "55"), ("80-25%", "60"), ("1,234.5*2", "2469"), ("0.1+0.2", "0.3"), ("1/3*3", "1"),
                        ("2^10", "1024"), ("10÷4", "2.5"), ("sqrt(16)=", "4"), ("007+1", "8"), ("2^100", "1.2676506002e30")): self.assertEqual(sums.work_out(s), want, s)

    def test_not_sums(self):
        for s in ("", "42", "-5", "7-zip", "README", "e", "2 +", "10/0", "9**9**9", "2**99999", "3 4", "(1,2)", "a+1", "sqrt(-1)", "ln(0)", "1e999999999*2", "__import__('os').getcwd()", "2 .real", "(" * 5000, "1+" * 5000 + "1"): self.assertIsNone(sums.work_out(s), s[:40])


class Reload(unittest.TestCase):
    """What the shell hands to the one that replaces it."""

    def setUp(self):
        self.folder = carry.folder; carry.folder = lambda: TMP.name + "/reload"
        self.own = notify.Gio.bus_own_name_on_connection; notify.Gio.bus_own_name_on_connection = lambda *a: 1
        conf.set_many("notifications", dict(enabled=True, quiet=False, muted=""))

    def tearDown(self): carry.clear(); carry.folder = self.folder; notify.Gio.bus_own_name_on_connection = self.own

    def test_once_and_only_while_fresh(self):
        self.assertIsNone(carry.take("x")); carry.put("x", [1, "é"]); self.assertEqual(os.stat(TMP.name + "/reload/x").st_mode & 0o77, 0)
        self.assertEqual(carry.take("x"), [1, "é"]); self.assertIsNone(carry.take("x"))
        carry.put("x", 1); t = time.time; time.time = lambda: t() + 100
        try: self.assertIsNone(carry.take("x"))
        finally: time.time = t
        with open(TMP.name + "/reload/x", "w") as f: f.write("{")
        self.assertIsNone(carry.take("x"))

    def test_why_it_failed(self):
        f = dialogs.reload_trouble
        self.assertIn("where they should be: the Finder (cheetah-finder).", f("a warning\nMissing: the Finder (cheetah-finder)\n"))
        self.assertIn("an error in it: ImportError: no", f("Traceback (most recent call last):\n  File x\nImportError: no\n")); self.assertIn("cheetah-wm did not finish", f("\nNo answer: cheetah-wm did not finish within 30 seconds."))
        self.assertIn("It gave no reason.", f("")); self.assertIn("--reinstall cheetah-desktop", f("x"))

    def test_notifications(self):
        r = Gdk.Rectangle(); r.width, r.height = 1280, 800
        n = notify.Notifier(Bus(), lambda: r)
        n.show("Mail", "Old", hints={"image-data": (1, 1, 3, False, 8, 3, b"abc"), "urgency": 1}, timeout=30); pump(lambda: n.missed)
        n.show("Music", "Song", hints={"transient": True}); n.show("Mail", "Open", "body", actions=("default", "Show"), sender=":1.7"); n.show("Cheetah", "Ours", clicked=print); n.keep()
        for b in list(n.bubbles): b.close(2)
        m = notify.Notifier(Bus(), lambda: r); self.assertEqual([(x.title, x.sender, x.opens()) for x in m.missed], [("Open", ":1.7", True), ("Old", None, False)])
        self.assertTrue(m.unseen); self.assertGreater(m.show("Mail", "Next"), 4); m.bubbles[0].close(2)

    def test_clipboard(self):
        text = clipboard.Entry("text", clipboard.clip.text_formats("one\ntwo"), "one\ntwo", "TextEdit", 5.0)
        pic = clipboard.Entry("picture", {"image/png": b"\x89PNG\0\xff"}, "1 × 1, 6 bytes", "Preview", 4.0)
        a = clipboard.History.__new__(clipboard.History); a.entries, a.current, a.saver, a.on = [text, pic], text, 0, True; a.keep()
        b = clipboard.History.__new__(clipboard.History); b.entries = []; front = b.unkeep()
        self.assertEqual([(e.key, e.formats, e.source, e.when) for e in b.entries], [(e.key, e.formats, e.source, e.when) for e in a.entries]); self.assertIs(front, b.entries[0]); self.assertIsNone(b.unkeep())
        a.on = False; a.keep(); self.assertIsNone(b.unkeep())


class Missed(unittest.TestCase):
    def setUp(self):
        self.own = notify.Gio.bus_own_name_on_connection; notify.Gio.bus_own_name_on_connection = lambda *a: 1
        self.bus = Bus(); r = Gdk.Rectangle(); r.width, r.height = 1280, 800
        self.n = notify.Notifier(self.bus, lambda: r)
        conf.set_many("notifications", dict(enabled=True, quiet=False, muted=""))

    def tearDown(self):
        for b in list(self.n.bubbles): b.close(2)
        notify.Gio.bus_own_name_on_connection = self.own

    def titles(self): return [m.title for m in self.n.missed]
    def closed(self): return [s[1:] for s in self.bus.sent if s[0] == "NotificationClosed"]

    def test_one_that_ran_out_is_kept_and_stays_open(self):
        i = self.n.show("Mail", "Hello", timeout=30); self.assertEqual(self.titles(), [])
        pump(lambda: self.n.missed); self.assertEqual(self.titles(), ["Hello"]); self.assertTrue(self.n.unseen); self.assertEqual(self.closed(), [])
        self.n.clear(); self.assertEqual(self.closed(), [(i, 2)]); self.assertEqual(self.titles(), [])

    def test_one_that_was_clicked_is_not(self):
        self.n.show("Mail", "Hello", actions=("default", "")); self.n.bubbles[0].act("default")
        self.assertEqual(self.titles(), []); self.assertEqual([s[0] for s in self.bus.sent], ["ActionInvoked", "NotificationClosed"])

    def test_do_not_disturb_lists_all_but_urgent_ones(self):
        conf.set("notifications", "quiet", True)
        self.n.show("Mail", "Later"); self.n.show("Battery", "Now", hints={"urgency": 2}); self.n.show("Mail", "Newest")
        self.assertEqual(self.titles(), ["Newest", "Later"]); self.assertEqual([b.note.title for b in self.n.bubbles], ["Now"]); self.assertEqual(self.closed(), [])

    def test_silenced_programs_and_passing_ones_are_not_listed(self):
        conf.set("notifications", "muted", "Noise"); conf.set("notifications", "quiet", True)
        self.n.show("Noise", "x"); self.n.show("Music", "Next song", hints={"transient": True}); self.assertEqual(self.titles(), [])
        conf.set("notifications", "enabled", False); self.n.show("Mail", "x"); self.assertEqual(self.titles(), [])

    def test_a_program_can_replace_and_withdraw(self):
        conf.set("notifications", "quiet", True)
        i = self.n.show("Copy", "10%"); self.assertEqual(self.n.show("Copy", "20%", replaces=i), i); self.assertEqual(self.titles(), ["20%"])

        class Inv: return_value = staticmethod(lambda v: None)
        self.n.call(None, ":1.5", "", "", "CloseNotification", GLib.Variant("(u)", (i,)), Inv); self.assertEqual(self.titles(), []); self.assertEqual(self.closed(), [(i, 3)])

    def test_opening_one_from_the_list(self):
        conf.set("notifications", "quiet", True); launched = []
        real, notify.appdb.launch = notify.appdb.launch, lambda a, *x: launched.append(a); self.n.app_of = lambda n: "the program"
        try:
            i = self.n.show("Mail", "Hi", actions=("default", ""), sender=":1.5"); self.n.open(self.n.missed[0])
            self.assertEqual(self.bus.sent, [("ActionInvoked", i, "default"), ("NotificationClosed", i, 2)]); self.assertEqual(launched, [])
            self.bus.here = False; self.n.show("Mail", "Hi", actions=("default", ""), sender=":1.5"); self.n.open(self.n.missed[0]); self.assertEqual(launched, ["the program"])
            got = []; self.n.show("Calendar", "Tea", actions=("default", ""), clicked=got.append); self.n.open(self.n.missed[0]); self.assertEqual(got, ["default"])
        finally: notify.appdb.launch = real

    def test_the_list_has_an_end(self):
        conf.set("notifications", "quiet", True)
        for k in range(notify.MOST + 3): self.n.show("Mail", str(k))
        self.assertEqual(len(self.n.missed), notify.MOST); self.assertEqual(self.titles()[0], str(notify.MOST + 2)); self.assertEqual(len(self.closed()), 3)

    def test_plain(self): self.assertEqual(notify.plain('<b>One</b> &amp; <a href="x">two</a>'), "One & two"); self.assertEqual(notify.plain("a < b"), "a < b")


class Launcher(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(dir=TMP.name); self.home = dialogs.GLib.get_home_dir
        for p in ("deep/er/report.txt", "old report.txt", "report cards/x", "Reporting.odt", ".report"):
            os.makedirs(os.path.dirname(os.path.join(self.d, p)), exist_ok=True); open(os.path.join(self.d, p), "w").close()

        class Lib:
            get_home_dir = staticmethod(lambda: self.d)
            def __getattr__(_, n): return getattr(GLib, n)
        dialogs.GLib = Lib(); self.l = dialogs.Launcher(None)

    def tearDown(self): self.l.halt(); self.l.destroy(); dialogs.GLib = GLib; shutil.rmtree(self.d)

    def test_files(self):
        self.l.entry.set_text("report"); files = lambda: [r[1] for r in self.l.store if r[3].startswith("file:")]
        pump(lambda: len(files()) == 4)
        self.assertEqual(files(), ["report.txt", "report cards", "Reporting.odt", "old report.txt"])
        self.l.entry.set_text(""); self.assertEqual(files(), []); self.assertIsNone(self.l.files)

    def test_sum(self):
        self.l.entry.set_text("12*7"); self.assertEqual(self.l.store[0][1], "= 84"); self.assertEqual(self.l.ok.get_label(), "Copy")
        self.l.entry.set_text("x"); self.assertFalse(any(r[3].startswith("sum:") for r in self.l.store))


class Portal(unittest.TestCase):
    def test_dark_mode_is_told(self):
        own = portal.Gio.bus_own_name_on_connection; portal.Gio.bus_own_name_on_connection = lambda *a: 1
        try:
            conf.set("appearance", "dark", False); bus = Bus(); p = portal.Settings(bus, conf); out = []

            class Inv:
                return_value = staticmethod(lambda v: out.append(v.unpack()[0])); return_dbus_error = staticmethod(lambda *a: out.append("no"))
            ask = lambda m, v: p.call(None, "", "", "", m, v, Inv)
            ask("Read", GLib.Variant("(ss)", (portal.SPACE, portal.KEY))); ask("Read", GLib.Variant("(ss)", (portal.SPACE, "other")))
            for spaces in ([], [""], ["org.freedesktop.*"], ["org.gnome.*"]): ask("ReadAll", GLib.Variant("(as)", (spaces,)))
            told = {portal.SPACE: {portal.KEY: 2}}; self.assertEqual(out, [2, "no", told, told, told, {}])
            p.changed(); self.assertEqual(bus.sent, []); conf.set("appearance", "dark", True); p.changed(); p.changed()
            self.assertEqual(bus.sent, [("SettingChanged", portal.SPACE, portal.KEY, 1)])
        finally: portal.Gio.bus_own_name_on_connection = own


if __name__ == "__main__": unittest.main()
