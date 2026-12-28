#!/usr/bin/env python3
"""What is written down at logout and opened again at the next login."""
import os
import sys
import tempfile
import unittest

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.update(XDG_STATE_HOME=TMP.name + "/state", CHEETAH_CONFIG=TMP.name + "/cheetah.conf")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import reopen  # noqa: E402

PREVIEW, EDITOR = "org.cheetah.Preview.desktop", "org.cheetah.TextEdit.desktop"


def row(app, document="", **more): return dict(app=app, document=document, **more)


class Reopen(unittest.TestCase):
    def test_read_once(self):
        reopen.save(dict(windows=[row(PREVIEW)]))
        self.assertEqual(os.stat(reopen.path()).st_mode & 0o777, 0o600)
        self.assertEqual(reopen.take(), dict(windows=[row(PREVIEW)]))
        self.assertEqual(reopen.take(), {})

    def test_a_damaged_file_is_nothing(self):
        reopen.save([])
        self.assertEqual(reopen.take(), {})
        with open(reopen.path(), "w") as h: h.write("{")
        self.assertEqual(reopen.take(), {})

    def test_each_program_once_with_its_documents(self):
        a, b = os.path.join(TMP.name, "a.txt"), os.path.join(TMP.name, "b.txt")
        for f in (a, b): open(f, "w").close()
        rows = [row(EDITOR, a), row(PREVIEW), row(EDITOR, b), row(EDITOR, a), row(EDITOR, TMP.name + "/gone.txt")]
        self.assertEqual(reopen.starts(rows), [(EDITOR, [a, b]), (PREVIEW, [])])
        self.assertEqual(reopen.starts(rows, {EDITOR}), [(PREVIEW, [])])

    def test_the_window_with_the_document_gets_its_place(self):
        rows = [row(EDITOR, "/a"), row(EDITOR, "/b"), row(PREVIEW)]
        self.assertEqual(reopen.pick(rows, EDITOR, "/b")["document"], "/b")
        self.assertEqual(reopen.pick(rows, EDITOR, "")["document"], "/a")
        self.assertIsNone(reopen.pick(rows, EDITOR, ""))
        self.assertEqual(rows, [row(PREVIEW)])


if __name__ == "__main__": unittest.main()
