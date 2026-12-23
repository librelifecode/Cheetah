#!/usr/bin/env python3
"""Reminders in the menu bar: when they are shown, put off and left out.

The file's name matters: test_core must be loaded first, as it chooses where settings
are read from."""
import json
import os
import sys
import tempfile
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gi                                                                    # noqa: E402
gi.require_version("Gtk", "3.0"); gi.require_version("Gdk", "3.0"); gi.require_version("GdkX11", "3.0")
from cheetah.shell import agenda                                             # noqa: E402


class Shell:
    def __init__(self): self.notifier, self.shown = self, []
    def show(self, app, title, body, icon, actions, timeout, clicked): self.shown.append((title, body, clicked))


class Reminders(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory(); self.addCleanup(t.cleanup); self.dir = os.path.join(t.name, "cheetah", "calendars"); os.makedirs(self.dir)
        for p in (mock.patch.object(agenda.GLib, "get_user_data_dir", lambda: t.name), mock.patch.object(agenda, "spawn", lambda *a: self.started.append(a))): p.start(); self.addCleanup(p.stop)
        self.started = []

    def agenda(self, *rows, made=0):
        now = time.time(); rows = [dict(at=now + a, start=now + s, all_day=False, title=t, place="<b>") for t, a, s in rows]
        with open(self.dir + "/upcoming.json", "w") as f: json.dump(dict(made=now - made, servers=False, days={}, reminders=rows), f)
        self.shell = Shell(); return agenda.Agenda(self.shell)

    def titles(self): return [t for t, _, _ in self.shell.shown]

    def test_missed_while_off(self): self.agenda(("still ahead", -3600, 600), ("long over", -7200, -7000), ("just begun", -60, -60), ("later", 600, 1200)); self.assertEqual(self.titles(), ["still ahead", "just begun"])

    def test_only_once(self):
        a = self.agenda(("x", -60, 600)); a.check(); a.read(); self.assertEqual(self.titles(), ["x"])
        agenda.Agenda(self.shell); self.assertEqual(self.titles(), ["x"])          # nor after the shell was started again

    def test_put_off(self):
        a = self.agenda(("x", -60, 600)); title, body, click = self.shell.shown[0]; self.assertIn("&lt;b&gt;", body); click("later"); a.check(); self.assertEqual(len(self.shell.shown), 1)
        with mock.patch.object(agenda.time, "time", lambda t=time.time(): t + 600): a.check()
        self.assertEqual(len(self.shell.shown), 2); self.shell.shown[1][2]("default"); self.assertEqual(self.started[0][:2], ("cheetah-calendar", "--date"))

    def test_an_old_file_is_renewed(self):
        a = self.agenda(made=90000); a.begun -= 60; a.check(); a.check(); self.assertEqual(self.started, [("cheetah-calendar", "--sync")])

    def test_no_calendar_no_work(self): a = agenda.Agenda(Shell()); a.begun -= 60; a.check(); self.assertEqual((self.started, a.today()), ([], []))


if __name__ == "__main__": unittest.main()
