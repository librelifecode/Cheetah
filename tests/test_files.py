#!/usr/bin/env python3
"""Archives (making, listing, taking out) and picture conversion. No display needed."""
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile

TMP = tempfile.TemporaryDirectory(prefix="cheetah-test-")
os.environ.setdefault("CHEETAH_CONFIG", TMP.name + "/cheetah.conf")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import gi                                                                # noqa: E402
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf                                      # noqa: E402
from cheetah import archives, pictures                                   # noqa: E402


def tree(root):
    os.makedirs(os.path.join(root, "Photos", ".hidden"))
    with open(os.path.join(root, "a.txt"), "w") as f: f.write("hello\n")
    with open(os.path.join(root, "-dash.txt"), "w") as f: f.write("dash\n")
    with open(os.path.join(root, "Photos", "n.txt"), "w") as f: f.write("1\n" * 5000)
    with open(os.path.join(root, "Photos", ".hidden", "x"), "w") as f: f.write("x")


class Archives(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = tempfile.mkdtemp(dir=TMP.name)
        cls.src = os.path.join(cls.d, "src"); os.makedirs(cls.src); tree(cls.src)

    def make(self, fmt, password=None, hidden=True):
        ext = next(e for k, _, e in archives.FORMATS if k == fmt)
        out = os.path.join(self.d, "t-%s-%s-%s%s" % (fmt.replace(".", ""), bool(password), hidden, ext))
        r = subprocess.run(archives.make_command(fmt, out, ["a.txt", "./-dash.txt", "Photos"], "fast", password, hidden), cwd=self.src, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return out

    def test_every_format_round_trip(self):
        for fmt, _, _ in archives.FORMATS:
            if not archives.available(fmt): continue
            with self.subTest(fmt=fmt):
                out = self.make(fmt)
                names = {e.name for e in archives.list_entries(out)}
                self.assertTrue({"a.txt", "-dash.txt", "Photos", "Photos/n.txt", "Photos/.hidden/x"} <= names, names)
                dest = tempfile.mkdtemp(dir=self.d)
                archives.extract(out, ["Photos"], dest)
                self.assertTrue(os.path.exists(os.path.join(dest, "Photos", "n.txt")))
                self.assertFalse(os.path.exists(os.path.join(dest, "a.txt")))      # only what was chosen

    def test_leaving_out_hidden_files(self):
        out = self.make("tar.gz", hidden=False)
        names = {e.name for e in archives.list_entries(out)}
        self.assertIn("Photos/n.txt", names)
        self.assertFalse(any(".hidden" in n for n in names), names)

    @unittest.skipUnless(archives.seven(), "needs 7-Zip")
    def test_passwords(self):
        for fmt in ("zip", "7z"):
            with self.subTest(fmt=fmt):
                out = self.make(fmt, password="pw")
                if fmt == "7z":                          # the names are hidden too
                    with self.assertRaises(archives.NeedPassword): archives.list_entries(out)
                entries = archives.list_entries(out, "pw")
                dest = tempfile.mkdtemp(dir=self.d)
                with self.assertRaises(archives.NeedPassword): archives.extract(out, ["a.txt"], dest, "wrong", entries)
                archives.extract(out, ["a.txt"], dest, "pw", entries)
                with open(os.path.join(dest, "a.txt")) as f: self.assertEqual(f.read(), "hello\n")

    def test_unsafe_names_are_refused(self):
        bad = os.path.join(self.d, "bad.zip")
        with zipfile.ZipFile(bad, "w") as z:
            z.writestr("../escape.txt", "no"); z.writestr("/abs.txt", "no"); z.writestr("ok/fine.txt", "yes")
        names = {e.name for e in archives.list_entries(bad)}
        self.assertEqual(names, {"abs.txt", "ok", "ok/fine.txt"})
        dest = tempfile.mkdtemp(dir=self.d)
        archives.extract(bad, ["ok"], dest)
        self.assertFalse(os.path.exists(os.path.join(self.d, "escape.txt")))
        self.assertTrue(os.path.exists(os.path.join(dest, "ok", "fine.txt")))

    def test_single_file(self):
        p = os.path.join(self.d, "note.txt")
        with open(p, "w") as f: f.write("compressed\n")
        subprocess.run(["gzip", "-k", p], check=True)
        e = archives.list_entries(p + ".gz")
        self.assertEqual([x.name for x in e], ["note.txt"])
        dest = tempfile.mkdtemp(dir=self.d)
        archives.extract(p + ".gz", ["note.txt"], dest)
        with open(os.path.join(dest, "note.txt")) as f: self.assertEqual(f.read(), "compressed\n")


class Pictures(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(dir=TMP.name)
        pb = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 40, 30)
        pb.fill(0x3366ff80)
        self.png = os.path.join(self.d, "Pic.png"); pb.savev(self.png, "png", [], [])

    def test_convert_beside_the_original(self):
        kinds = [k for k, _, _ in pictures.writable()]
        self.assertIn("jpeg", kinds)
        for k in kinds:
            with self.subTest(kind=k):
                out = pictures.convert(self.png, k)
                self.assertEqual(os.path.dirname(out), self.d)
                self.assertEqual(pictures.kind_for(out), k)
                pb = GdkPixbuf.Pixbuf.new_from_file(out)
                self.assertEqual((pb.get_width(), pb.get_height()), (40, 30))

    def test_names_never_clash(self):
        a = pictures.convert(self.png, "jpeg"); b = pictures.convert(self.png, "jpeg")
        self.assertNotEqual(a, b)
        self.assertEqual(os.path.basename(a), "Pic.jpg")

    def test_jpeg_has_no_transparency(self):
        pb = GdkPixbuf.Pixbuf.new_from_file(pictures.convert(self.png, "jpeg"))
        self.assertFalse(pb.get_has_alpha())


if __name__ == "__main__":
    unittest.main()
