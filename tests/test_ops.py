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

    # --- replacing
    def undo(self): ops.history.undo(); pump(lambda: not ops.running)
    def redo(self): ops.history.redo(); pump(lambda: not ops.running)

    def need_trash(self):
        if not ops.can_trash(Gio.File.new_for_path(self.make("probe"))): self.skipTest("no Trash on this disk")
        os.unlink(self.path("probe"))

    def test_replace_can_be_undone(self):
        self.need_trash()
        for move in (False, True):
            self.make("one/f.txt", b"new"); self.make("two/f.txt", b"old")
            before = tree(self.d); self.answers = ["Replace"]
            wait(ops.copy_or_move([uri(self.path("one/f.txt"))], uri(self.path("two")), move))
            after = tree(self.d)
            self.assertEqual(after["two/f.txt"], b"new"); self.assertEqual("one/f.txt" in after, not move)
            for _ in range(2):
                self.undo(); self.assertEqual(tree(self.d), before)
                self.redo(); self.assertEqual(tree(self.d), after)
            self.undo(); self.assertEqual(self.answers, [])

    def test_replacing_twice_brings_back_the_right_one(self):
        self.need_trash()
        self.make("a/f", b"A"); self.make("b/f", b"B"); self.make("dst/f", b"first")
        for n in "ab": self.answers = ["Replace"]; wait(ops.copy_or_move([uri(self.path(n, "f"))], uri(self.path("dst"))))
        now = lambda: tree(self.path("dst"))
        self.assertEqual(now(), {"f": b"B"})
        self.undo(); self.assertEqual(now(), {"f": b"A"}); self.undo(); self.assertEqual(now(), {"f": b"first"})
        self.redo(); self.redo(); self.assertEqual(now(), {"f": b"B"}); self.undo(); self.undo(); self.assertEqual(now(), {"f": b"first"})

    def test_replace_inside_a_merge_can_be_undone(self):
        self.need_trash()
        for move in (False, True):
            self.make("one/F/same", b"mine"); self.make("one/F/new", b"n"); self.make("one/F/sub/x", b"1"); self.make("two/F/same", b"theirs"); self.make("two/F/sub/x", b"2"); self.make("two/F/kept", b"k")
            before = tree(self.d); self.answers = ["Merge", ("Replace", True)]
            wait(ops.copy_or_move([uri(self.path("one/F"))], uri(self.path("two")), move))
            after = tree(self.d)
            self.assertEqual(tree(self.path("two/F")), {"same": b"mine", "new": b"n", "sub": None, "sub/x": b"1", "kept": b"k"}); self.assertEqual("one/F" in after, not move)
            self.undo(); self.assertEqual(tree(self.d), before)
            self.redo(); self.assertEqual(tree(self.d), after)
            self.undo(); self.assertEqual(tree(self.d), before)

    def test_a_file_and_a_folder_replace_each_other(self):
        self.need_trash()
        self.make("one/F/x", b"1"); self.make("two/F", b"a file")
        for src, dst in (("one/F", "two"), ("two/F", "one")):
            before = tree(self.d); self.answers = ["Replace"]
            wait(ops.copy_or_move([uri(self.path(src))], uri(self.path(dst))))
            self.assertEqual(tree(self.path(dst, "F")) if src == "one/F" else tree(self.path(dst))["F"], {"x": b"1"} if src == "one/F" else b"a file")
            self.undo(); self.assertEqual(tree(self.d), before)

    def test_undo_when_the_trash_was_emptied(self):
        self.need_trash()
        self.make("one/f", b"new"); old = Gio.File.new_for_path(self.make("two/f", b"old")); mark = ops.ident(old); self.answers = ["Replace"]
        wait(ops.copy_or_move([uri(self.path("one/f"))], uri(self.path("two"))))
        for p in ops.in_trash(old, mark): os.unlink(p.get_path() if isinstance(p, Gio.File) else p)      # only ours: this may be a real Trash
        self.answers = ["Skip"]
        self.undo()
        self.assertEqual(tree(self.path("two")), {"f": b"new"}); self.assertIn("no longer in the Trash", self.asked[-1])

    def test_replace_without_a_trash(self):
        self.make("one/f", b"new"); self.make("two/f", b"old")
        real, ops.can_trash = ops.can_trash, lambda f: False
        try:
            for move in (False, True):
                self.answers = ["Replace"]; wait(ops.copy_or_move([uri(self.path("one/f"))], uri(self.path("two")), move))
                self.assertEqual(tree(self.path("two")), {"f": b"new"}); self.assertEqual(ops.history.undos, [])
        finally: ops.can_trash = real

    def test_a_failed_replace_keeps_the_old_one(self):
        self.make("one/f", b"new"); self.make("two/f", b"old"); before = tree(self.d)
        real = Gio.File.trash

        def no(self_, c): raise GLib.Error.new_literal(Gio.io_error_quark(), "no", Gio.IOErrorEnum.PERMISSION_DENIED)
        cls = type(Gio.File.new_for_path("/"))
        cls.trash = no
        real_can, ops.can_trash = ops.can_trash, lambda f: True
        try:
            for move in (False, True):
                self.answers = ["Replace", "Skip"]; wait(ops.copy_or_move([uri(self.path("one/f"))], uri(self.path("two")), move))
                self.assertEqual(tree(self.d), before)
        finally: del cls.trash; ops.can_trash = real_can; self.assertEqual(Gio.File.trash, real)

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
