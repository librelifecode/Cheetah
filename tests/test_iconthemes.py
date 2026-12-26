#!/usr/bin/env python3
"""Icon themes from GitHub: addresses, hostile archives, and making a theme of one. No network is used."""
import io
import os
import re
import struct
import sys
import tarfile
import tempfile
import unittest
import zlib
from unittest import mock

import gi
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf                                     # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from cheetah import iconthemes as T                                      # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def read(path):
    with open(path, encoding="utf-8") as f: return f.read()


def png(w=16, h=16, colour=(40, 90, 220)):
    chunk = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    rows = (b"\0" + bytes(colour + (255,)) * w) * h if w * h < 1 << 20 else b""
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def index(*dirs, name="Test", extra=""):
    return ("[Icon Theme]\nName=%s\n%sDirectories=%s\n" % (name, extra, ",".join(d for d, *_ in dirs))
            + "".join("[%s]\nSize=%d\nType=%s\nContext=%s\n" % d for d in dirs)).encode()


BIG, SMALL = ("128x128/apps", 128, "Fixed", "Applications"), ("16x16/places", 16, "Fixed", "Places")


class Fetched(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory(prefix="cheetah-test-"); self.addCleanup(t.cleanup)
        self.dir = t.name
        self.homes = os.path.join(t.name, "stores"), os.path.join(t.name, "icons")
        p = mock.patch.object(T, "homes", lambda: self.homes); p.start(); self.addCleanup(p.stop)

    def archive(self, *entries):
        """entries: (name, bytes) for files, (name, "target") for links, or a TarInfo."""
        out = io.BytesIO()
        with tarfile.open(fileobj=out, mode="w:gz") as tar:
            for e in entries:
                if isinstance(e, tarfile.TarInfo): tar.addfile(e); continue
                i = tarfile.TarInfo(e[0])
                if isinstance(e[1], str): i.type, i.linkname = tarfile.SYMTYPE, e[1]; tar.addfile(i)
                else: i.size = len(e[1]); tar.addfile(i, io.BytesIO(e[1]))
        return out.getvalue()

    def unpack(self, *entries):
        a, root = os.path.join(self.dir, "a.tar.gz"), os.path.join(self.dir, "root")
        with open(a, "wb") as f: f.write(self.archive(*entries))
        os.mkdir(root); T.unpack(a, root)
        return sorted(os.path.relpath(os.path.join(d, f), root) for d, ds, fs in os.walk(root) for f in fs + [x for x in ds if os.path.islink(os.path.join(d, x))])

    def install(self, *entries, address="https://github.com/Some-One/Theme"):
        data = self.archive(*entries)
        with mock.patch.object(T, "fetch", lambda o, n, r, out, *a: out.write(data)): return T.install(address)


class Addresses(unittest.TestCase):
    def test_good(self):
        for a in ("https://github.com/o/n", "github.com/o/n/", " https://www.github.com/o/n.git ", "http://github.com/o/n?tab=readme#x"):
            self.assertEqual(T.parse(a), ("o", "n", None, ""), a)
        self.assertEqual(T.parse("https://github.com/o/n/tree/main/a/b%20c"), ("o", "n", "main", "a/b c"))

    def test_bad(self):
        for a in ("", "x", "https://github.com/o", "https://example.com/o/n", "https://github.com.example.com/o/n", "https://github.com@example.com/o/n", "https://me:pw@github.com/o/n",
                  "file:///etc/passwd", "ftp://github.com/o/n", "https://github.com:8443/o/n", "https://github.com/o/..", "https://github.com/o/n/tree/main/../..", "https://github.com/o/n/tree/a%2fb",
                  "https://github.com/o/n/blob/main/x", "https://github.com/%2e%2e/n", "https://[github.com/o/n", "https://github.com/o/n%0d%0aX"):
            with self.assertRaises(T.Trouble, msg=a): T.parse(a)

    def test_redirects_stay_on_github(self):
        T.check_host("https://codeload.github.com/o/n")
        for u in ("http://codeload.github.com/o/n", "https://example.com/", "https://codeload.github.com.example.com/", "file:///etc/passwd", "https://127.0.0.1/", "https://github.com:22/"):
            with self.assertRaises(T.Trouble, msg=u): T.check_host(u)


class Archives(Fetched):
    def test_only_pictures(self):
        hidden, dev, hard = tarfile.TarInfo("r/dev.png"), tarfile.TarInfo("r/fifo.png"), tarfile.TarInfo("r/hard.png")
        hidden.type, dev.type, hard.type, hard.linkname = tarfile.CHRTYPE, tarfile.FIFOTYPE, tarfile.LNKTYPE, "/etc/passwd"
        got = self.unpack(("r/index.theme", b"x"), ("r/a.png", png()), ("r/a.svg", b"<svg/>"), ("r/install.sh", b"#!/bin/sh"), ("r/fake.png", b"#!/bin/sh"), ("r/fake.svg", b"no"),
                          ("r/huge.png", png(50000, 50000)), ("r/bomb.svg", b'<!DOCTYPE x [<!ENTITY a "bb"><!ENTITY b "&a;&a;">]><svg/>'), ("r/file.svg", b'<!DOCTYPE x [<!ENTITY a SYSTEM "file:///etc/passwd">]><svg/>'),
                          ("r/many.svg", b'<!DOCTYPE x [<!ENTITY a "' + b"b" * 300 + b'">]><svg>' + b"&a;" * 2001 + b"</svg>"), ("r/.git/a.png", png()), ("r/x.xpm", b"x"), ("r/fat.svg", b"<svg/>" + b" " * T.MAX_PICTURE), hidden, dev, hard)
        self.assertEqual(got, ["a.png", "a.svg", "index.theme"])

    def test_addresses_drawing_programs_define(self):
        ns = b'<!DOCTYPE svg [\n<!ENTITY ns_svg "http://www.w3.org/2000/svg">\n<!ENTITY ns_ai \'http://ns.adobe.com/x/\'>]><svg xmlns="&ns_svg;"/>'
        self.assertEqual(self.unpack(("r/a.svg", ns)), ["a.svg"])

    def test_pictures_under_the_wrong_name(self):
        self.assertEqual(self.unpack(("r/a.png", b"<svg/>"), ("r/b.svg", png()), ("r/link.png", "a.png"), ("r/again.png", "link.png"), ("r/c.svg", "b.svg")), ["a.svg", "again.svg", "b.png", "c.png", "link.svg"])
        for f in ("again.svg", "c.png"): self.assertTrue(os.path.isfile(os.path.join(self.dir, "root", f)), f)

    def test_windows_icons(self):
        def ico(w, h, body, bits=32, size=None, start=None): return struct.pack("<HHHBBBBHHII", 0, 1, 1, w % 256, h % 256, 0, 0, 1, bits, len(body) if size is None else size, 22 if start is None else start) + body
        def bmp(w, h, px, bits=32): return struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, bits, 0, 0, 0, 0, 0, 0) + px + bytes(4 * h)
        px = bytes((1, 2, 3, 4)) * 2 + bytes((5, 6, 7, 8)) * 2                     # blue, green, red, opacity; the bottom row first
        self.assertEqual(self.unpack(("r/disk.png", ico(2, 2, bmp(2, 2, px)))), ["disk.png"])
        with open(os.path.join(self.dir, "root", "disk.png"), "rb") as f: p = GdkPixbuf.PixbufLoader(); p.write(f.read()); p.close()
        p = p.get_pixbuf()
        self.assertEqual((p.get_width(), p.get_height(), p.get_pixels()[:4], p.get_pixels()[p.get_rowstride():][:4]), (2, 2, bytes((7, 6, 5, 8)), bytes((3, 2, 1, 4))))
        self.assertEqual(T.picture(ico(16, 16, png())), (".png", png()))
        whole = ico(2, 2, bmp(2, 2, px))
        for bad in (ico(2, 2, bmp(2, 2, px)[:44]), ico(2, 2, bmp(2, 2, px, 8)), ico(2, 2, bmp(-2, 2, px)), ico(2, 2, bmp(2, 1 << 29, px)), ico(2, 2, b"x", start=1 << 31), ico(2, 2, png(50000, 50000)), b"\0\0\1\0", *(whole[:n] for n in range(4, 60, 5))):
            self.assertIsNone(T.picture(bad))

    def test_nothing_leaves_the_folder(self):
        got = self.unpack(("r/../../out.png", png()), ("/abs/../x.png", png()), ("r/a/../../../out.png", png()), ("r/ok.png", png()), ("r/a\nb.png", png()),
                          ("r/up", "../.."), ("r/etc", "/etc"), ("r/passwd.png", "/etc/passwd"), ("r/s.png", "../../a.tar.gz"), ("r/loop1.png", "loop2.png"), ("r/loop2.png", "loop1.png"),
                          ("r/d", "/tmp"), ("r/d/in.png", png()), ("r/self", "."), ("r/gone.png", "nothing.png"), ("r/odd.png", "index.theme"), ("r/good.png", "ok.png"))
        self.assertEqual(got, ["d/in.png", "good.png", "ok.png"])        # d became a folder, not the link
        self.assertEqual(sorted(os.listdir(self.dir)), ["a.tar.gz", "root"])

    def test_links_through_links(self):
        self.unpack(("r/a/x.png", png()), ("r/b", "a"), ("r/c", "b"), ("r/y.png", "c/x.png"), ("r/sneaky.png", "c/../../../a.tar.gz"))
        root = os.path.join(self.dir, "root")
        self.assertEqual((os.readlink(root + "/c"), os.readlink(root + "/y.png")), ("a", "a/x.png"))
        self.assertFalse(os.path.lexists(root + "/sneaky.png"))

    def test_limits_and_damage(self):
        with mock.patch.object(T, "MAX_ENTRIES", 2), self.assertRaises(T.Trouble): self.install(*(("r/%d.png" % n, png()) for n in range(3)))
        with mock.patch.object(T, "MAX_UNPACKED", 100), self.assertRaises(T.Trouble): self.install(("r/big.bin", b"0" * 200))
        whole = self.archive(("r/a.png", png()), ("r/noise", os.urandom(50000)))
        for data in (b"not an archive", b"", whole[:len(whole) // 2]):
            with mock.patch.object(T, "fetch", lambda o, n, r, out, *a: out.write(data)), self.assertRaises(T.Trouble): T.install("github.com/o/n")
        self.assertEqual(os.listdir(self.homes[0]), [])


class Themes(Fetched):
    def names(self, ident): return {f: os.path.basename(os.readlink(os.path.join(self.homes[1], ident, "cheetah-names", f))) for f in os.listdir(os.path.join(self.homes[1], ident, "cheetah-names"))}

    def test_install_update_remove(self):
        i = self.install(("r/index.theme", index(BIG, name="Old")), ("r/128x128/apps/system-file-manager.png", png(128, 128)), ("r/128x128/apps/old.png", png()))
        self.assertEqual(i, "github.some-one.theme")
        self.assertEqual(self.names(i), {"cheetah-finder.png": "system-file-manager.png"})
        text = read(os.path.join(self.homes[1], i, "index.theme"))
        self.assertIn("Inherits=Cheetah,", text); self.assertRegex(text, r"\[128x128/apps\]\nSize=128\nType=Scalable")
        self.assertEqual(self.install(("r/index.theme", index(BIG, name="New")), ("r/128x128/apps/a.png", png(128, 128))), i)
        self.assertFalse(os.path.exists(os.path.join(self.homes[1], i, "128x128/apps/old.png")))
        with self.assertRaises(T.Trouble): self.install(("r/readme.png", png()))     # a failure leaves what was there
        self.assertIn("Name=New", read(os.path.join(self.homes[1], i, "index.theme")))
        T.remove(i)
        self.assertEqual((os.listdir(self.homes[0]), os.listdir(self.homes[1])), ([], []))

    def test_only_its_own_are_removed(self):
        os.makedirs(os.path.join(self.homes[1], "Mine")); os.makedirs(os.path.join(self.homes[1], "github.mine"))
        os.symlink(self.dir, os.path.join(self.homes[1], "github.other"))
        for i in ("Mine", "github.mine", "github.other", "Cheetah", "../icons"): self.assertIsNone(T.store_of(i), i); T.remove(i)
        self.assertEqual(sorted(os.listdir(self.homes[1])), ["Mine", "github.mine", "github.other"])

    def test_several_in_one_repository(self):
        parts = [("r/A/index.theme", index(BIG, name="A")), ("r/A/128x128/apps/a.png", png(128, 128)),
                 ("r/B/index.theme", index(BIG, name="B", extra="Inherits=A,breeze\n")), ("r/B/128x128/apps/a.png", "../../../A/128x128/apps/a.png"), ("r/B/128x128/apps/b.png", png(128, 128))]
        self.assertEqual(self.install(*parts), "github.some-one.theme.A")
        i = self.install(*parts, address="https://github.com/some-one/theme/tree/main/B")
        self.assertEqual((i, sorted(os.listdir(self.homes[1]))), ("github.some-one.theme.B", ["github.some-one.theme.A", "github.some-one.theme.B"]))
        self.assertIn("Inherits=github.some-one.theme.A,Cheetah,", read(os.path.join(self.homes[1], i, "index.theme")))
        self.assertTrue(os.path.isfile(os.path.join(self.homes[1], i, "128x128/apps/a.png")))
        with self.assertRaises(T.Trouble): self.install(*parts, address="https://github.com/some-one/theme/tree/main/C")

    def test_names_that_mean_the_same(self):
        i = self.install(("r/index.theme", index(BIG)), ("r/128x128/apps/preferences-system-bluetooth.png", png(128, 128)), ("r/128x128/apps/drive-harddisk.png", png(128, 128)))
        names = self.names(i)
        for n in ("blueman", "pref-bluetooth"): self.assertEqual(names[n + ".png"], "preferences-system-bluetooth.png")
        self.assertEqual(names["drive-harddisk-system.png"], "drive-harddisk.png")
        self.assertNotIn("cheetah-finder.png", names)

    def test_themes_added_earlier_get_new_names(self):
        grey = png(colour=(90, 90, 90))
        with mock.patch.object(T, "ALIASES", {k: v for k, v in T.ALIASES.items() if k != "cheetah-photos"}), mock.patch.object(T, "own_names", dict):
            i = self.install(("r/index.theme", index(BIG, SMALL, ("128x128/places", 128, "Fixed", "Places"), name="Old", extra="Inherits=x\n")), ("r/128x128/apps/f-spot.png", png(128, 128)), ("r/128x128/apps/cheese.png", png(128, 128)),
                             ("r/128x128/places/folder.png", png(128, 128)), ("r/16x16/places/folder.png", grey), ("r/16x16/places/theirs.png", "folder.png"))
        before, path = self.names(i), os.path.join(self.homes[1], i, "index.theme")
        self.assertNotIn("cheetah-photos.png", before); self.assertEqual(before["theirs.png"], "folder.png")
        old = read(path)
        T.refresh()
        after = self.names(i)
        self.assertEqual(after["cheetah-photos.png"], "f-spot.png")
        self.assertEqual({n: after.get(n) for n in before}, before)
        groups = lambda t: [sorted(l for l in g.splitlines() if not l.startswith("X-Cheetah-Names=")) for g in t.split("\n\n")]
        self.assertEqual(groups(read(path)), groups(old))
        with mock.patch.object(T, "add_names") as again: T.refresh()              # nothing to do the second time
        again.assert_not_called()

    def test_the_browser_gets_a_compass_among_mac_icons(self):
        app = lambda *names: mock.patch.object(T.Gio.AppInfo, "get_default_for_type", lambda *a: mock.Mock(get_icon=lambda: T.Gio.ThemedIcon.new_from_names(names)) if names else None)
        links = lambda i: {f: os.path.basename(os.path.realpath(os.path.join(self.homes[1], i, "cheetah-browser", f))) for f in os.listdir(os.path.join(self.homes[1], i, "cheetah-browser"))}
        parts = ("r/index.theme", index(BIG)), ("r/128x128/apps/firefox.png", png(128, 128))
        with app("librewolf"):
            mac = self.install(*parts, address="github.com/x/Mac-OS-X-Cheetah"); safari = self.install(*parts, ("r/128x128/apps/Safari.png", png(128, 128)), address="github.com/x/macOS")
            other = self.install(*parts, address="github.com/x/Theme"); box = self.install(*parts, address="github.com/x/os-xtra")
        self.assertEqual((links(mac), links(safari)), ({"librewolf.svg": "cheetah-compass.svg"}, {"librewolf.png": "Safari.png"}))
        for i in (other, box): self.assertFalse(os.path.exists(os.path.join(self.homes[1], i, "cheetah-browser")))
        self.assertRegex(read(os.path.join(self.homes[1], mac, "index.theme")), r"(?m)^Directories=.*,cheetah-browser$"); self.assertNotIn("cheetah-browser", read(os.path.join(self.homes[1], other, "index.theme")))
        with app("firefox"): T.browser()                                  # the drawing the theme has of it stays, for when it is not the default
        self.assertEqual((links(mac), links(safari)), ({"firefox.svg": "cheetah-compass.svg"}, {"firefox.png": "Safari.png"}))
        self.assertTrue(os.path.isfile(os.path.join(self.homes[1], mac, "128x128/apps/firefox.png")))
        with app("firefox"), mock.patch.object(T.os, "rename") as again: T.browser()
        again.assert_not_called()
        with app(): T.browser()
        self.assertEqual((links(mac), links(safari)), ({}, {}))
        self.assertEqual([f for f in os.listdir(os.path.join(self.homes[1], mac)) if f.startswith(".")], [])

    def test_mac_sets_added_earlier_get_the_compass(self):
        with mock.patch.object(T, "layout", lambda ident, title, dirs, named: dirs), mock.patch.object(T, "browser"), mock.patch.object(T, "stamp", lambda own: "old"):
            i = self.install(("r/index.theme", index(BIG, name="OS X")), ("r/128x128/apps/a.png", png(128, 128)))
        with mock.patch.object(T.Gio.AppInfo, "get_default_for_type", lambda *a: mock.Mock(get_icon=lambda: T.Gio.ThemedIcon.new("librewolf"))): T.refresh()
        self.assertEqual(os.listdir(os.path.join(self.homes[1], i, "cheetah-browser")), ["librewolf.svg"])
        self.assertIn("[cheetah-browser]", read(os.path.join(self.homes[1], i, "index.theme")))

    def test_plain_folders_the_index_forgot(self):
        i = self.install(("r/index.theme", index(BIG)), ("r/128x128/apps/a.png", png(128, 128)), ("r/24x24/status/battery-000.png", png(24, 24)), ("r/24x24/odd/a.png", png(24, 24)))
        text = read(os.path.join(self.homes[1], i, "index.theme"))
        self.assertRegex(text, r"\[24x24/status\]\nSize=24\n"); self.assertNotIn("24x24/odd", text)

    def test_index_is_not_trusted(self):
        i = self.install(("r/index.theme", index(BIG, ("../../..", 16, "Fixed", "Places"), ("/etc", 16, "Fixed", "Places"), ("missing", 16, "Fixed", "Places"), extra="Inherits=../../x\nHidden=true\nExec=sh\n")),
                         ("r/128x128/apps/a.png", png(128, 128)))
        text = read(os.path.join(self.homes[1], i, "index.theme"))
        self.assertEqual(re.findall(r"^\[(.*)\]", text, re.M), ["Icon Theme", "128x128/apps"])
        for bad in ("..", "/etc", "Exec", "Hidden", "missing"): self.assertNotIn(bad, text)

    def test_grey_places_give_way_to_coloured_ones(self):
        large = ("128x128/places", 128, "Fixed", "Places")
        i = self.install(("r/index.theme", index(SMALL, large)), ("r/128x128/places/folder.png", png(128, 128)), ("r/16x16/places/folder.png", png(colour=(90, 90, 90))), ("r/16x16/places/inode-directory.png", "folder.png"),
                         ("r/16x16/places/user-trash.png", png(colour=(90, 90, 90))), ("r/128x128/places/user-home.png", png(128, 128)), ("r/16x16/places/user-home.png", png()))
        self.assertEqual(os.listdir(os.path.join(self.homes[1], i, "16x16/places")), ["user-home.png"])     # the Trash is only there in small, so Cheetah's is used

    def test_tiny_drawings_are_not_enlarged(self):
        bar = ("22x22/status", 22, "Fixed", "Status")
        i = self.install(("r/index.theme", index(SMALL, bar)), ("r/16x16/places/drive-harddisk.png", png()), ("r/16x16/places/theirs.png", png()), ("r/16x16/places/drive-harddisk-symbolic.png", png()), ("r/22x22/status/nm-signal-50.png", png(22, 22)))
        top = os.path.join(self.homes[1], i)
        self.assertEqual((os.listdir(top + "/16x16/places"), os.listdir(top + "/22x22/status")), (["theirs.png"], ["nm-signal-50.png"]))


    def test_bitmaps_are_judged_by_their_true_size(self):
        i = self.install(("r/index.theme", index(("scalable/places", 16, "Scalable", "Places"), ("128x128/places", 128, "Scalable", "Places"))), ("r/scalable/places/folder.png", png()),
                         ("r/scalable/places/link.png", "folder.png"), ("r/scalable/places/user-home.svg", b"<svg/>"), ("r/128x128/places/folder.png", png(128, 128)))
        self.assertEqual(os.listdir(os.path.join(self.homes[1], i, "scalable/places")), ["user-home.svg"])
        self.assertIn("Directories=128x128/places,scalable/places", read(os.path.join(self.homes[1], i, "index.theme")))


    def test_folders_the_index_leaves_out(self):
        i = self.install(("r/index.theme", index(BIG, ("same", 128, "Fixed", "Places"))), ("r/scalable/apps/a.png", png()), ("r/scalable/apps/b.png", png(128, 128)), ("r/128x128/apps/b.png", "../../scalable/apps/b.png"),
                         ("r/128x128/apps/c.png", "b.png"), ("r/other/d.png", png(128, 128)), ("r/same", "other"))
        top = os.path.join(self.homes[1], i)
        self.assertEqual(sorted(os.listdir(top)), ["128x128", "index.theme", "other", "same"])
        self.assertEqual((sorted(os.listdir(top + "/128x128/apps")), os.listdir(top + "/same")), (["b.png", "c.png"], ["d.png"]))
        for f in ("b.png", "c.png"): self.assertTrue(os.path.isfile(os.path.join(top, "128x128/apps", f)), f)


class Defaults(unittest.TestCase):
    def test_cheetah_has_every_name(self):
        have = {f[:-4] for _, _, fs in os.walk(os.path.join(ROOT, "data", "icons", "Cheetah")) for f in fs if f.endswith(".svg")}
        used = set(re.findall(r'"((?:cheetah|pref|applications)-[a-z-]+)"', "".join(read(os.path.join(d, f)) for d, _, fs in os.walk(os.path.join(ROOT, "cheetah")) for f in fs if f.endswith(".py"))))
        icons = {n for n in used if n.startswith(("pref-", "applications-"))} - {"pref-cell", "pref-group"} | set(re.findall(r"^Icon=(.+)$", "".join(read(os.path.join(ROOT, "data/applications", f)) for f in os.listdir(os.path.join(ROOT, "data/applications")) if f.endswith(".desktop")), re.M))
        self.assertEqual(sorted(icons - have), []); self.assertGreater(len(icons), 40)
        self.assertEqual([n for n in T.ALIASES if n not in have], [])

    def test_the_icons_are_the_ones_drawn_here(self):
        import subprocess
        with tempfile.TemporaryDirectory(prefix="cheetah-test-") as t:
            subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen_icons.py"), t + "/x"], check=True, stdout=subprocess.DEVNULL)
            tree = lambda top: {os.path.relpath(os.path.join(d, f), top): read(os.path.join(d, f)) for d, _, fs in os.walk(top) for f in fs}
            self.assertTrue(tree(t + "/x") == tree(os.path.join(ROOT, "data", "icons", "Cheetah")), "run make assets; nothing else belongs in data/icons/Cheetah")


if __name__ == "__main__": unittest.main()
