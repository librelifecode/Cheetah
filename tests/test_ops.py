#!/usr/bin/env python3
"""The Finder's file operations, on throwaway folders. Needs a display (any)."""
import os
import shutil
import stat
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah.finder import ops                                    # noqa: E402
from cheetah.ui import Gio, GLib                                  # noqa: E402

uri = lambda p: GLib.filename_to_uri(p)


def pump(until, limit=15):
    end = time.monotonic() + limit
    c = GLib.MainContext.default()
    while not until():
        if time.monotonic() > end: raise TimeoutError("operation did not finish")
        c.iteration(False) or time.sleep(.003)


def wait(job):
    if job: pump(lambda: job not in ops.running)
    return job


def tree(root):
    """{relative path: contents, link target or None for a folder}"""
    out = {}
    for d, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(d, n); r = os.path.relpath(p, root)
            if os.path.islink(p): out[r] = "->" + os.readlink(p)
            elif os.path.isdir(p): out[r] = None
            else:
                with open(p, "rb") as f: out[r] = f.read()
    return out


class Ops(unittest.TestCase):
    def setUp(self):
        base = os.path.expanduser("~/.cache"); os.makedirs(base, exist_ok=True)
        self.d = tempfile.mkdtemp(prefix="cheetah-test-", dir=base)
        self.answers, self.asked = [], []
        self.real_alert = ops.alert
        ops.alert = self.fake_alert
        ops.history.undos.clear(); ops.history.redos.clear()

    def tearDown(self):
        ops.alert = self.real_alert
        shutil.rmtree(self.d, ignore_errors=True)

    def fake_alert(self, parent, text, detail="", buttons=("OK",), done=None, icon=None, default=None, extra=None):
        self.asked.append(text)
        a = self.answers.pop(0) if self.answers else buttons[-1]
        if isinstance(a, tuple): a, every = a; extra.set_active(every)
        self.assertIn(a, buttons)
        if done: GLib.idle_add(lambda: done(a) and False)

    def make(self, rel, data=b"x", mode=None):
        p = os.path.join(self.d, rel); os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f: f.write(data)
        if mode is not None: os.chmod(p, mode)
        return p

    def path(self, *a): return os.path.join(self.d, *a)

    def sample(self, name="src"):
        self.make(name + "/a.txt", b"alpha"); self.make(name + "/sub/b.bin", b"\0" * 70000); self.make(name + "/sub/deep/run.sh", b"#!/bin/sh\n", 0o755)
        os.symlink("a.txt", self.path(name, "link")); os.symlink("/nonexistent", self.path(name, "dangling")); os.makedirs(self.path(name, "empty"))
        os.symlink("/etc", self.path(name, "etc"))
        return self.path(name)

    # --- copy
    def test_copy_tree(self):
        s = self.sample(); os.mkdir(self.path("dst"))
        wait(ops.copy_or_move([uri(s)], uri(self.path("dst"))))
        self.assertEqual(tree(s), tree(self.path("dst/src")))
        self.assertTrue(os.stat(self.path("dst/src/sub/deep/run.sh")).st_mode & stat.S_IXUSR)
        self.assertEqual(self.asked, [])

    def test_paste_in_place_makes_a_copy(self):
        a = self.make("n.tar.gz", b"1")
        wait(ops.copy_or_move([uri(a)], uri(self.d))); wait(ops.copy_or_move([uri(a)], uri(self.d)))
        self.assertEqual(sorted(os.listdir(self.d)), ["n copy 2.tar.gz", "n copy.tar.gz", "n.tar.gz"])

    def test_into_itself_is_refused(self):
        s = self.sample(); before = tree(self.d)
        for move in (False, True): self.assertIsNone(ops.copy_or_move([uri(s)], uri(self.path("src/sub")), move))
        self.assertEqual(before, tree(self.d)); self.assertEqual(len(self.asked), 2)

    def test_conflict_answers(self):
        self.make("one/f.txt", b"new"); self.make("two/f.txt", b"old")
        for answer, want in (("Skip", {"f.txt": b"old"}), ("Stop", {"f.txt": b"old"}), ("Keep Both", {"f.txt": b"old", "f 2.txt": b"new"}), ("Replace", {"f.txt": b"new", "f 2.txt": b"new"})):
            self.answers = [answer]
            wait(ops.copy_or_move([uri(self.path("one/f.txt"))], uri(self.path("two"))))
            self.assertEqual(tree(self.path("two")), want, answer)

    def test_apply_to_all(self):
        for n in "abc": self.make("one/" + n, b"new"); self.make("two/" + n, b"old")
        self.answers = [("Skip", True)]
        wait(ops.copy_or_move([uri(self.path("one", n)) for n in "abc"], uri(self.path("two"))))
        self.assertEqual(len(self.asked), 1); self.assertEqual(set(tree(self.path("two")).values()), {b"old"})

    def test_merge_keeps_what_was_there(self):
        self.make("one/F/new", b"1"); self.make("two/F/old", b"2")
        self.answers = ["Merge"]
        wait(ops.copy_or_move([uri(self.path("one/F"))], uri(self.path("two")), True))
        self.assertEqual(tree(self.path("two")), {"F": None, "F/new": b"1", "F/old": b"2"}); self.assertFalse(os.path.exists(self.path("one/F")))

    def test_skipped_items_survive_a_move(self):
        self.make("one/F/same", b"mine"); self.make("one/F/other", b"o"); self.make("two/F/same", b"theirs")
        self.answers = ["Merge", "Skip"]
        wait(ops.copy_or_move([uri(self.path("one/F"))], uri(self.path("two")), True))
        self.assertEqual(tree(self.path("one")), {"F": None, "F/same": b"mine"})
        self.assertEqual(tree(self.path("two")), {"F": None, "F/same": b"theirs", "F/other": b"o"})

    def test_unreadable_source_is_reported_and_kept(self):
        if os.getuid() == 0: self.skipTest("root can read anything")
        self.make("one/ok", b"1"); self.make("one/secret", b"2", 0o000); os.mkdir(self.path("two"))
        self.answers = ["Skip"]
        wait(ops.copy_or_move([uri(self.path("one"))], uri(self.path("two"))))
        self.assertEqual(sorted(os.listdir(self.path("two/one"))), ["ok"]); self.assertTrue(os.path.exists(self.path("one/secret"))); os.chmod(self.path("one/secret"), 0o600)

    # --- move
    def test_move_and_undo(self):
        s = self.sample(); want = tree(s); os.mkdir(self.path("dst"))
        wait(ops.copy_or_move([uri(s)], uri(self.path("dst")), True))
        self.assertFalse(os.path.exists(s)); self.assertEqual(tree(self.path("dst/src")), want)
        ops.history.undo(); pump(lambda: not ops.running)
        self.assertEqual(tree(s), want); self.assertEqual(os.listdir(self.path("dst")), [])
        ops.history.redo(); pump(lambda: not ops.running)
        self.assertFalse(os.path.exists(s)); self.assertEqual(tree(self.path("dst/src")), want)

    def test_move_between_disks(self):
        shm = "/dev/shm"
        if not os.access(shm, os.W_OK) or os.stat(shm).st_dev == os.stat(self.d).st_dev: self.skipTest("no second disk")
        other = tempfile.mkdtemp(prefix="cheetah-test-", dir=shm)
        try:
            s = self.sample(); want = tree(s)
            wait(ops.copy_or_move([uri(s)], uri(other), True))
            self.assertEqual(tree(os.path.join(other, "src")), want); self.assertFalse(os.path.exists(s)); self.assertTrue(os.path.isdir("/etc"))
            wait(ops.copy_or_move([uri(os.path.join(other, "src"))], uri(self.d), True))
            self.assertEqual(tree(s), want); self.assertEqual(os.listdir(other), [])
        finally: shutil.rmtree(other, ignore_errors=True)

    # --- delete and trash
    def test_delete_does_not_follow_links(self):
        self.make("precious/keep", b"!"); self.make("junk/x", b"")
        os.symlink(self.path("precious"), self.path("junk/link")); os.symlink(self.path("precious"), self.path("junk2"))
        wait(ops.delete([uri(self.path("junk")), uri(self.path("junk2"))]))
        self.assertEqual(tree(self.d), {"precious": None, "precious/keep": b"!"})

    def test_home_is_never_deleted_or_trashed(self):
        home = GLib.get_home_dir()
        self.assertIsNone(ops.delete([uri(home)])); self.assertIsNone(ops.trash([uri(os.path.dirname(home))]))
        self.assertEqual(len(self.asked), 2); self.assertTrue(os.path.isdir(home))

    def test_trash_and_undo(self):
        a = self.make("t/keep me.txt", b"42")
        wait(ops.trash([uri(a)]))
        self.assertFalse(os.path.exists(a))
        ops.history.undo(); pump(lambda: not ops.running)
        if not os.path.exists(a) and not ops.trash_entries(): self.skipTest("no trash:// here (gvfs)")
        with open(a, "rb") as f: self.assertEqual(f.read(), b"42")

    # --- names
    def test_rename(self):
        a = self.make("a.txt"); self.make("b.txt", b"b")
        self.assertIsNone(ops.rename(Gio.File.new_for_path(a), "b.txt")); self.assertIsNone(ops.rename(Gio.File.new_for_path(a), "x/y"))
        r = ops.rename(Gio.File.new_for_path(a), "ünï.txt"); self.assertTrue(os.path.exists(self.path("ünï.txt")))
        ops.history.undo(); self.assertTrue(os.path.exists(a)); self.assertIsNotNone(r)
        with open(self.path("b.txt"), "rb") as f: self.assertEqual(f.read(), b"b")

    def test_swap_names(self):
        from cheetah.finder import info
        a, b = self.make("a", b"A"), self.make("b", b"B")

        class Win:
            select_later = staticmethod(lambda u: None)
            dialog_parent = staticmethod(lambda: None)
        info.rename_all([(Gio.File.new_for_path(a), "a", "b"), (Gio.File.new_for_path(b), "b", "a")], Win)
        self.assertEqual(tree(self.d), {"a": b"B", "b": b"A"})
        ops.history.undo(); self.assertEqual(tree(self.d), {"a": b"A", "b": b"B"})

    def test_split_ext(self):
        for name, want in (("a.txt", ("a", ".txt")), ("a.tar.gz", ("a", ".tar.gz")), (".bashrc", (".bashrc", "")), ("no", ("no", ""))): self.assertEqual(ops.split_ext(name), want)

    def test_compress(self):
        s = self.sample()
        os.unlink(self.path("src/dangling"))
        wait(ops.compress([s]))
        made = [n for n in os.listdir(self.d) if n.startswith("src.")]
        self.assertEqual(len(made), 1); self.assertGreater(os.path.getsize(self.path(made[0])), 100)


if __name__ == "__main__": unittest.main()
