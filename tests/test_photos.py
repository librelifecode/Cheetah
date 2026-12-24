#!/usr/bin/env python3
"""The photo library behind Photos: dates, import, albums and the index.  Needs no display."""
import datetime
import json
import os
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import photolib                                             # noqa: E402
from cheetah.photolib import Gio                                         # noqa: E402


def jpeg(date=None, turn=1, extra=b"", order="<"):
    """The head of a JPEG, with EXIF DateTimeOriginal if a date is given."""
    text = (date or "").encode() + b"\0"
    ifd0 = 8 + 2 + 2 * 12 + 4                                    # where the Exif IFD starts
    value = ifd0 + 2 + 12 + 4                                    # where its text is
    tiff = (b"II" if order == "<" else b"MM") + struct.pack(order + "HI", 42, 8)
    tiff += struct.pack(order + "H", 2) + struct.pack(order + "HHIHH", 0x112, 3, 1, turn, 0) + struct.pack(order + "HHII", 0x8769, 4, 1, ifd0) + struct.pack(order + "I", 0)
    tiff += struct.pack(order + "H", 1) + struct.pack(order + "HHII", 0x9003 if date else 0x9999, 2, len(text), value) + struct.pack(order + "I", 0) + text
    body = b"Exif\0\0" + tiff
    return b"\xff\xd8\xff\xe1" + struct.pack(">H", len(body) + 2) + body + b"\xff\xd9" + extra


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="cheetah-photos-")
        self.addCleanup(shutil.rmtree, self.tmp)
        self.root, self.card = os.path.join(self.tmp, "Library"), os.path.join(self.tmp, "card")
        os.makedirs(self.card)
        self.lib = photolib.Library(self.root)

    def file(self, name, data, mtime=None):
        p = os.path.join(self.card, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f: f.write(data)
        if mtime: os.utime(p, (mtime, mtime))
        return Gio.File.new_for_path(p)

    def one(self, name="a.jpg", data=None): return self.lib.import_files([self.file(name, data or jpeg("2021:03:04 05:06:07"))]).added[0]


class Dates(Case):
    def test_exif_in_either_byte_order(self):
        for order in "<>":
            date, turn, _ = photolib.exif_bytes(jpeg("2019:12:31 23:59:58", 6, order=order))
            self.assertEqual((date, turn), (datetime.datetime(2019, 12, 31, 23, 59, 58), 6))

    def test_rubbish_is_tolerated(self):
        good = jpeg("2019:01:01 00:00:00")
        for data in [b"", b"\xff\xd8", b"II*\0\xff\xff\xff\xff", b"\xff\xd8\xff\xe1\0\0Exif", jpeg("0000:00:00 00:00:00"), os.urandom(4000)] + [good[:n] for n in range(len(good))]:
            photolib.exif_bytes(data)

    def test_folder_is_by_exif_date_else_file_time(self):
        when = datetime.datetime(2018, 7, 9, 12).timestamp()
        r = self.lib.import_files([self.file("a.jpg", jpeg("2021:03:04 05:06:07")), self.file("b.mov", b"film", when)])
        self.assertEqual(r.added, ["Originals/2021/2021-03-04/a.jpg", "Originals/2018/2018-07-09/b.mov"])


class Import(Case):
    def test_the_same_picture_is_skipped_and_counted(self):
        self.one()
        r = self.lib.import_files([self.file("other/copy.jpg", jpeg("2021:03:04 05:06:07"))])
        self.assertEqual((r.added, r.duplicates, len(r.verified), len(self.lib.photos)), ([], 1, 1, 1))

    def test_a_name_clash_gets_a_number(self):
        first = self.one()
        second = self.one("b/a.jpg", jpeg("2021:03:04 05:06:07", extra=b"different"))
        self.assertTrue(second.endswith("a-2.jpg"))
        with open(self.lib.path(first), "rb") as f: self.assertEqual(f.read(), jpeg("2021:03:04 05:06:07"))

    def test_folders_are_walked_and_other_files_left(self):
        self.file("DCIM/100/x.JPG", jpeg()); self.file("DCIM/100/notes.txt", b"no"); self.file("DCIM/.hidden/y.jpg", b"no")
        root = Gio.File.new_for_path(self.card)
        self.assertEqual([i.get_name() for _, i in photolib.walk(root)], ["x.JPG"])
        self.assertEqual([f.get_basename() for f in photolib.camera_folders(root)], ["DCIM"])

    def test_cancel_leaves_no_half_files(self):
        r = self.lib.import_files([self.file("a.jpg", jpeg())], stop=lambda: True)
        self.assertTrue(r.cancelled)
        self.assertEqual(self.lib.photos, {})


class Delete(Case):
    def test_only_checked_copies_are_deleted(self):
        a, b = self.file("a.jpg", jpeg(extra=b"a")), self.file("b.jpg", jpeg(extra=b"b"))
        r = self.lib.import_files([a, b])
        with open(self.lib.path(r.added[1]), "wb") as f: f.write(b"spoilt")
        deleted, failed = self.lib.delete_sources(r.verified)
        self.assertEqual((deleted, [n for n, _ in failed]), (1, ["b.jpg"]))
        self.assertFalse(a.query_exists(None)); self.assertTrue(b.query_exists(None))

    def test_a_changed_original_is_kept(self):
        a = self.file("a.jpg", jpeg())
        r = self.lib.import_files([a])
        self.file("a.jpg", jpeg(extra=b"new"))
        self.assertEqual(self.lib.delete_sources(r.verified)[0], 0)

    def test_a_short_read_is_not_verified(self):
        a = self.file("a.jpg", jpeg())
        with mock.patch.object(photolib.os.path, "getsize", return_value=3): r = self.lib.import_files([a])
        self.assertEqual((r.added, r.verified, len(r.failed)), ([], [], 1))


class Albums(Case):
    def test_albums(self):
        a, b = self.one(), self.one("b.jpg", jpeg("2022:01:01 00:00:00"))
        name = self.lib.new_album("Holiday")
        self.assertEqual(self.lib.new_album("Holiday"), "Holiday 2")
        self.lib.add_to_album(name, [b, a, b])
        self.assertEqual(self.lib.select(("album", name), sort="added_nothing"), [a, b])
        self.assertEqual(self.lib.rename_album(name, "Trip"), "Trip")
        self.assertEqual(self.lib.albums["Trip"], [b, a])
        self.lib.remove_from_album("Trip", [b])
        self.assertEqual(self.lib.albums["Trip"], [a])
        self.lib.delete_album("Trip")
        self.assertEqual(len(self.lib.photos), 2)

    def test_search_favourites_and_trash(self):
        a, b = self.one(), self.one("b.jpg", jpeg("2022:01:01 00:00:00"))
        self.lib.set_favourite([b], True)
        self.assertEqual(self.lib.select("favourites"), [b])
        self.assertEqual(self.lib.select(search="march 2021"), [a])
        album = self.lib.new_album("Snow"); self.lib.add_to_album(album, [b])
        self.assertEqual(self.lib.select(search="snow"), [b])
        self.assertEqual(self.lib.trash([b], os.unlink), [])
        self.assertEqual((list(self.lib.photos), self.lib.albums["Snow"]), ([a], []))

    def test_export_never_overwrites(self):
        a, out = self.one(), os.path.join(self.tmp, "out")
        os.makedirs(out)
        self.lib.export([a], out); self.lib.export([a], out)
        self.assertEqual(sorted(os.listdir(out)), ["a-2.jpg", "a.jpg"])


class Index(Case):
    def test_saved_and_read_back(self):
        a = self.one()
        self.lib.set_favourite([a], True); self.lib.save()
        with open(self.lib.index) as f: self.assertEqual(json.load(f)["version"], 1)
        self.assertTrue(photolib.Library(self.root).photos[a]["favourite"])

    def test_damaged_index_is_kept_and_rebuilt(self):
        a = self.one()
        with open(self.lib.index, "w") as f: f.write("{ not json")
        lib = photolib.Library(self.root); lib.scan(); lib.save()
        self.assertTrue(os.path.exists(self.lib.index + ".damaged"))
        self.assertEqual(list(lib.photos), [a])

    def test_missing_added_and_moved_files(self):
        a, b = self.one(), self.one("b.jpg", jpeg("2022:01:01 00:00:00"))
        album = self.lib.new_album("x"); self.lib.add_to_album(album, [a, b])
        self.lib.set_favourite([a], True)
        moved = "Originals/moved.jpg"
        os.rename(self.lib.path(a), self.lib.path(moved))
        os.unlink(self.lib.path(b))
        with open(self.lib.path("Originals/hand.png"), "wb") as f: f.write(b"put here by hand")
        self.lib.scan()
        self.assertEqual(sorted(self.lib.photos), ["Originals/hand.png", moved])
        self.assertEqual(self.lib.albums["x"], [moved])
        self.assertTrue(self.lib.photos[moved]["favourite"])

    def test_missing_originals_folder_drops_nothing(self):
        self.one()
        shutil.move(self.lib.originals, self.tmp + "/away")
        self.lib.scan()
        self.assertEqual(len(self.lib.photos), 1)


if __name__ == "__main__":
    unittest.main()
